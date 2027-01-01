#include "mm/mem_account.h"
#include "../../../../include/mm/aspace.h"
#include "../../../../include/hal/hal_pt.h"
#include "../../../../include/hal/hal_tlb.h"
#include "../../../../include/arch/arch_caps.h"
#include "../../../../include/mm.h"
#include "../../../../include/spinlock.h"
#include "hal/hal.h"
#include "../../../../include/numa.h"
#include "../../../../include/slab.h"
#include "../../../../include/mm/aspace_profile.h"
#include "../../../../include/debug/mm_invariants.h"
#include "../../../../include/kernel/status.h"
#include "../../../../include/mm/vm_mapping.h"
#include "../../../../include/mm/mpu_user_window.h"
#include "../../../../include/mm/demand_region.h"
#include "sched/sched.h"
#include "../../../../include/capability/cap_access.h"
#include "vm_region_index.h"
#include "hal/hal_boot.h"
#include "hal/hal_mm.h"
#include "bharat/cpu_limits.h"

static uint64_t next_as_id = 1;

static bool aspace_flags_require_rich_vm(uint32_t flags)
{
    /*
     * Conservative rule:
     * - flags == 0 means basic creation
     * - any unknown/non-zero flags are treated as requiring rich VM
     *
     * This keeps constrained profiles honest until a fuller flag taxonomy
     * exists.
     */
    if (flags == 0) {
        return false;
    }

    return true;
}

static bool aspace_profile_allows_create(aspace_profile_t profile, uint32_t flags)
{
    const bool rich = aspace_flags_require_rich_vm(flags);

    if (!rich) {
        return true;
    }

    switch (profile) {
        case ASPACE_PROFILE_FULL:
            return true;

        case ASPACE_PROFILE_SPLIT:
            /*
             * SPLIT semantics restrict specific rich VM flags that break isolation.
             * Dynamic mapping, shared memory, and explicit execute permissions are not inherently safe in SPLIT without capability checks,
             * but basic map flags are generally allowed for internal management.
             */
            if (flags & VM_PROT_EXEC) {
                return false;
            }
            return true;

        case ASPACE_PROFILE_FLAT:
        case ASPACE_PROFILE_REGION_ONLY:
            return false;

        default:
            return false;
    }
}

/* A region, with what the kernel keeps besides to find a mapping when it is revoked */
#define REGION_COST 256U
_Static_assert(sizeof(vm_region_t) <= REGION_COST, "region cost");

static vm_region_t *region_alloc(address_space_t *aspace, kstatus_t *status) {
    *status = mem_account_charge(aspace->account, REGION_COST);
    if (*status != K_OK) return NULL;
    vm_region_t *region = (vm_region_t *)kmalloc(sizeof(vm_region_t));
    if (!region) {
        mem_account_uncharge(aspace->account, REGION_COST);
        *status = K_ERR_NO_MEMORY;
        return NULL;
    }
    list_init(&region->pages);
    return region;
}

static void region_free(address_space_t *aspace, vm_region_t *region) {
    kfree(region);
    mem_account_uncharge(aspace->account, REGION_COST);
}

kstatus_t aspace_set_account(address_space_t *aspace, mem_account_t *account) {
    if (!aspace || aspace->account || aspace->regions) return K_ERR_BAD_STATE;
    kstatus_t status = mem_account_charge(account, sizeof(*aspace));
    if (status != K_OK) return status;
    status = prot_domain_set_account(aspace->prot_domain, account);
    if (status != K_OK) {
        mem_account_uncharge(account, sizeof(*aspace));
        return status;
    }
    aspace->account = mem_account_get(account);
    return K_OK;
}

static phys_addr_t aspace_create_root_pt_via_fallback(address_space_t *as) {
    if (active_hal_pt && active_hal_pt->create_address_space) {
        extern phys_addr_t vmm_get_kernel_root(void);
        return active_hal_pt->create_address_space(vmm_get_kernel_root());
    }
    return 0;
}

static phys_addr_t aspace_create_root_pt_from_prot_domain(address_space_t *as) {
    if (as->prot_domain && as->prot_domain->backend_state) {
        return (phys_addr_t)(uintptr_t)as->prot_domain->backend_state;
    }
    return 0;
}

int aspace_create(address_space_t **out_aspace, uint32_t flags) {
    mm_stats.aspace_create_calls++;
    MM_TRACE("ASPACE_CREATE profile=%d flags=%u\n", aspace_profile_get_current(), flags);
    MM_ASSERT(out_aspace != NULL, "out_aspace pointer must not be NULL");

    if (!out_aspace) return K_ERR_INVALID_ARG;

    aspace_profile_t profile = aspace_profile_get_current();
    if (!aspace_profile_is_supported(mem_model_get_current(), profile)) {
        mm_stats.aspace_rejected_by_profile++;
        mm_stats.aspace_create_failures++;
        return K_ERR_UNSUPPORTED; // Explicitly reject unsupported combinations
    }

    MM_ASSERT(aspace_profile_is_supported(mem_model_get_current(), profile), "Unsupported profile for current memory model");
    MM_WARN(!(profile == ASPACE_PROFILE_REGION_ONLY && aspace_flags_require_rich_vm(flags)), "REGION_ONLY should not allow rich VM flags");

    if (!aspace_profile_allows_create(profile, flags)) {
        mm_stats.aspace_rejected_by_profile++;
        mm_stats.aspace_create_failures++;
        return K_ERR_PROFILE_RESTRICTED; // Explicitly reject unsupported rich/full-VM semantics
    }

    address_space_t *as = (address_space_t *)kmalloc(sizeof(address_space_t));
    if (!as) { mm_stats.aspace_create_failures++; return K_ERR_NO_MEMORY; }

    mem_model_t current_model = mem_model_get_current();

    as->account = NULL;
#if defined(BHARAT_COPY_ON_WRITE)
    list_init(&as->shared);
#endif

    // Create protection domain backend first
    as->prot_domain = NULL;
    kstatus_t pd_err = prot_domain_create(&as->prot_domain);
    if (pd_err != K_OK && current_model != MEM_MODEL_NONE) {
        kfree(as);
        mm_stats.aspace_create_failures++;
        return pd_err;
    }

    // Setup page table / root_pt based on profile/model
    if (current_model == MEM_MODEL_MPU || profile == ASPACE_PROFILE_REGION_ONLY) {
        // MPU strictly bypasses page-table root allocation and TLB setup
        as->root_pt = 0;
    } else {
        if (!active_hal_pt) hal_pt_init();

        // TODO(PR3.1-TRANSITION): Isolate legacy root PT allocation logic while transitioning fully to prot_domain backend
        as->root_pt = aspace_create_root_pt_from_prot_domain(as);
        if (!as->root_pt) {
            as->root_pt = aspace_create_root_pt_via_fallback(as);
            if (!as->root_pt && active_hal_pt && active_hal_pt->create_address_space) {
                if (as->prot_domain) {
                    prot_domain_destroy(as->prot_domain);
                }
                kfree(as);
                return K_ERR_NO_MEMORY;
            }
        }
    }

    as->object_id = atomic64_fetch_and_add_ptr(&next_as_id, 1);
    as->owner_core_id = hal_cpu_get_id();
    spin_lock_init(&as->lock);
    as->tlb_gen = 1;
    as->active_mask = 0;
    as->state = ASPACE_STATE_CREATED;
    as->being_freed = false;
    as->changer = NULL;
    as->change_awaited = false;
    as->regions_tree_root = NULL;
    as->regions = NULL;
    as->region_count = 0;
    as->window_granules = 0;
    as->flags = flags;
    as->owner = NULL;
    as->timing_class = 0; // default VM_TIMING_BEST_EFFORT

    if (arch_has_cap(ARCH_CAP_USERSPACE_HIGHHALF) && arch_has_cap(ARCH_CAP_64BIT_VA)) {
        as->user_base = BHARAT_USER_IMAGE_BASE;
        as->user_limit = 0x0000003FFFFFFFFFULL;
    } else {
        // Compact 32-bit layout
        as->user_base = BHARAT_USER_IMAGE_BASE;
#if BHARAT_MPU_USER_SIZE > 0
        as->user_limit = as->user_base - 1ULL; /* empty until a program claims a block */
#else
        as->user_limit = 0x7FFFFFFF;
#endif
    }

    *out_aspace = as;
    return K_OK;
}

/* No CPU uses the tables any more and a CPU that leaves them flushes its TLB, so the
 * pages may be reused at once. */
static void aspace_free_owned_pages(address_space_t *aspace, const vm_region_t *region) {
    for (size_t off = 0; off < region->length; off += PAGE_SIZE) {
        uintptr_t page = 0;
        uint32_t prot = 0;
        if (prot_domain_query_region(aspace->prot_domain, region->base + off, &page, &prot) ==
                K_OK && page != 0U) {
            pmm_free_page((void *)page);
            mem_account_uncharge(aspace->account, PAGE_SIZE);
        }
        sched_pause_long_work();
    }
}

int aspace_destroy(address_space_t *aspace) {
    if (!aspace) return K_ERR_INVALID_ARG;
    if (aspace->being_freed || aspace_get_active_mask(aspace) != 0U) return K_ERR_BUSY;

    /* Capabilities must not keep a record of a mapping in a freed address space */
    kstatus_t ended = cap_access_end_object(aspace);
    if (ended != K_OK) return ended;

    /* From here on nobody else finds a region. The lock is not held while they are freed,
     * because more urgent threads may run in between. */
    spin_lock(&aspace->lock);
    aspace->being_freed = true;
    aspace->state = ASPACE_STATE_DYING;
    vm_region_t *curr = aspace->regions;
    aspace->regions_tree_root = NULL;
    aspace->regions = NULL;
    aspace->region_count = 0;
    spin_unlock(&aspace->lock);

    while (curr) {
        vm_region_t *next = curr->next;

        if (curr->object) {
            // Check if we need to flush/sync file-backed objects before releasing
            if (curr->object->kind == VM_OBJECT_FILE && (curr->prot & VM_PROT_WRITE)) {
                // If the object has a release hook, it will handle flushing or closing
                // For now, we rely on the object's release operation.
            }
            vm_object_release(curr->object);
        }
        if ((curr->region_flags & VM_REGION_FLAG_OWNS_PAGES) != 0U) {
            aspace_free_owned_pages(aspace, curr);
        }
        demand_region_free_pages(aspace, curr);

        region_free(aspace, curr);
        curr = next;
        sched_pause_long_work();
    }

    spin_lock(&aspace->lock);
    if (aspace->prot_domain && aspace->prot_domain->backend_state == (void*)(uintptr_t)aspace->root_pt) {
        // Handled by prot_domain_destroy
    } else if (active_hal_pt) {
        active_hal_pt->destroy_address_space(aspace->root_pt);
    }

    if (aspace->prot_domain) {
        prot_domain_destroy(aspace->prot_domain);
        aspace->prot_domain = NULL;
    }
    mpu_user_window_release(aspace);

    aspace->state = ASPACE_STATE_DESTROYED;
    spin_unlock(&aspace->lock);
    mem_account_t *account = aspace->account;
    kfree(aspace);
    mem_account_uncharge(account, sizeof(*aspace));
    mem_account_put(account);
    return K_OK;
}


// RB-Tree Helpers
static inline uintptr_t max_ptr(uintptr_t a, uintptr_t b) {
    return a > b ? a : b;
}

static void update_max_end(vm_region_t *node) {
    if (!node) return;
    node->max_end = node->base + node->length;
    if (node->left && node->left->max_end > node->max_end) {
        node->max_end = node->left->max_end;
    }
    if (node->right && node->right->max_end > node->max_end) {
        node->max_end = node->right->max_end;
    }
}

static void rotate_left(address_space_t *aspace, vm_region_t *x) {
    vm_region_t *y = x->right;
    x->right = y->left;
    if (y->left != NULL) y->left->parent = x;
    y->parent = x->parent;
    if (x->parent == NULL) aspace->regions_tree_root = y;
    else if (x == x->parent->left) x->parent->left = y;
    else x->parent->right = y;
    y->left = x;
    x->parent = y;
    update_max_end(x);
    update_max_end(y);
}

static void rotate_right(address_space_t *aspace, vm_region_t *y) {
    vm_region_t *x = y->left;
    y->left = x->right;
    if (x->right != NULL) x->right->parent = y;
    x->parent = y->parent;
    if (y->parent == NULL) aspace->regions_tree_root = x;
    else if (y == y->parent->right) y->parent->right = x;
    else y->parent->left = x;
    x->right = y;
    y->parent = x;
    update_max_end(y);
    update_max_end(x);
}

static void insert_fixup(address_space_t *aspace, vm_region_t *z) {
    while (z->parent != NULL && z->parent->color == 1) {
        if (z->parent == z->parent->parent->left) {
            vm_region_t *y = z->parent->parent->right;
            if (y != NULL && y->color == 1) {
                z->parent->color = 0;
                y->color = 0;
                z->parent->parent->color = 1;
                z = z->parent->parent;
            } else {
                if (z == z->parent->right) {
                    z = z->parent;
                    rotate_left(aspace, z);
                }
                z->parent->color = 0;
                z->parent->parent->color = 1;
                rotate_right(aspace, z->parent->parent);
            }
        } else {
            vm_region_t *y = z->parent->parent->left;
            if (y != NULL && y->color == 1) {
                z->parent->color = 0;
                y->color = 0;
                z->parent->parent->color = 1;
                z = z->parent->parent;
            } else {
                if (z == z->parent->left) {
                    z = z->parent;
                    rotate_right(aspace, z);
                }
                z->parent->color = 0;
                z->parent->parent->color = 1;
                rotate_left(aspace, z->parent->parent);
            }
        }
    }
    aspace->regions_tree_root->color = 0;
}

static void tree_insert(address_space_t *aspace, vm_region_t *z) {
    vm_region_t *y = NULL;
    vm_region_t *x = aspace->regions_tree_root;
    while (x != NULL) {
        y = x;
        if (z->base < x->base) {
            x = x->left;
        } else {
            x = x->right;
        }
    }
    z->parent = y;
    if (y == NULL) {
        aspace->regions_tree_root = z;
    } else if (z->base < y->base) {
        y->left = z;
    } else {
        y->right = z;
    }
    z->left = NULL;
    z->right = NULL;
    z->color = 1; // Red
    update_max_end(z);

    vm_region_t *curr = z;
    while (curr) {
        update_max_end(curr);
        curr = curr->parent;
    }
    insert_fixup(aspace, z);
}

static void tree_transplant(address_space_t *aspace, vm_region_t *u, vm_region_t *v) {
    if (u->parent == NULL) {
        aspace->regions_tree_root = v;
    } else if (u == u->parent->left) {
        u->parent->left = v;
    } else {
        u->parent->right = v;
    }
    if (v != NULL) {
        v->parent = u->parent;
    }
}

static vm_region_t* tree_minimum(vm_region_t *x) {
    while (x->left != NULL) {
        x = x->left;
    }
    return x;
}

static void delete_fixup(address_space_t *aspace, vm_region_t *x, vm_region_t *x_parent) {
    while (x != aspace->regions_tree_root && (x == NULL || x->color == 0)) {
        if (x == x_parent->left) {
            vm_region_t *w = x_parent->right;
            if (w != NULL && w->color == 1) {
                w->color = 0;
                x_parent->color = 1;
                rotate_left(aspace, x_parent);
                w = x_parent->right;
            }
            if (w == NULL || ((w->left == NULL || w->left->color == 0) && (w->right == NULL || w->right->color == 0))) {
                if (w != NULL) w->color = 1;
                x = x_parent;
                x_parent = x->parent;
            } else {
                if (w->right == NULL || w->right->color == 0) {
                    if (w->left != NULL) w->left->color = 0;
                    w->color = 1;
                    rotate_right(aspace, w);
                    w = x_parent->right;
                }
                if (w != NULL) {
                    w->color = x_parent->color;
                    if (w->right != NULL) w->right->color = 0;
                }
                x_parent->color = 0;
                rotate_left(aspace, x_parent);
                x = aspace->regions_tree_root;
            }
        } else {
            vm_region_t *w = x_parent->left;
            if (w != NULL && w->color == 1) {
                w->color = 0;
                x_parent->color = 1;
                rotate_right(aspace, x_parent);
                w = x_parent->left;
            }
            if (w == NULL || ((w->right == NULL || w->right->color == 0) && (w->left == NULL || w->left->color == 0))) {
                if (w != NULL) w->color = 1;
                x = x_parent;
                x_parent = x->parent;
            } else {
                if (w->left == NULL || w->left->color == 0) {
                    if (w->right != NULL) w->right->color = 0;
                    w->color = 1;
                    rotate_left(aspace, w);
                    w = x_parent->left;
                }
                if (w != NULL) {
                    w->color = x_parent->color;
                    if (w->left != NULL) w->left->color = 0;
                }
                x_parent->color = 0;
                rotate_right(aspace, x_parent);
                x = aspace->regions_tree_root;
            }
        }
    }
    if (x != NULL) {
        x->color = 0;
    }
}

static void tree_remove(address_space_t *aspace, vm_region_t *z) {
    vm_region_t *y = z;
    vm_region_t *x = NULL;
    vm_region_t *x_parent = NULL;
    uint32_t y_original_color = y->color;

    if (z->left == NULL) {
        x = z->right;
        x_parent = z->parent;
        tree_transplant(aspace, z, z->right);
    } else if (z->right == NULL) {
        x = z->left;
        x_parent = z->parent;
        tree_transplant(aspace, z, z->left);
    } else {
        y = tree_minimum(z->right);
        y_original_color = y->color;
        x = y->right;

        if (y->parent == z) {
            x_parent = y;
        } else {
            x_parent = y->parent;
            tree_transplant(aspace, y, y->right);
            y->right = z->right;
            if (y->right) y->right->parent = y;
        }

        tree_transplant(aspace, z, y);
        y->left = z->left;
        if (y->left) y->left->parent = y;
        y->color = z->color;
    }

    vm_region_t *curr = x_parent;
    while(curr) {
        update_max_end(curr);
        curr = curr->parent;
    }

    if (y_original_color == 0) {
        delete_fixup(aspace, x, x_parent);
    }
}

static inline bool range_overlaps(uintptr_t a_base, uintptr_t a_end, uintptr_t b_base, uintptr_t b_end) {
    return !(a_end <= b_base || a_base >= b_end);
}

__attribute__((weak)) size_t hal_mm_kernel_ranges(const hal_mm_range_t **out) {
    *out = NULL;
    return 0U;
}

/* The highest range that overlaps, or NULL */
static const hal_mm_range_t *kernel_range_in(uint64_t base, uint64_t length) {
    const hal_mm_range_t *ranges = NULL;
    for (size_t i = hal_mm_kernel_ranges(&ranges); i > 0U; --i) {
        if (base < ranges[i - 1U].end && ranges[i - 1U].start < base + length)
            return &ranges[i - 1U];
    }
    return NULL;
}

kstatus_t aspace_find_free_from(address_space_t *aspace, uintptr_t start, size_t length,
                                uintptr_t *out_base) {
    uint64_t base = start > aspace->user_base ? start : aspace->user_base;
    kstatus_t status = K_OK;
    spin_lock(&aspace->lock);
    const vm_region_t *region = aspace->regions;
    for (;;) {
        const hal_mm_range_t *range = kernel_range_in(base, length);
        if (range) {
            base = range->end;
        } else if (region && region->base < base + length) {
            const uint64_t end = (uint64_t)region->base + region->length;
            if (end > base) base = (end + PAGE_SIZE - 1U) & ~(uint64_t)(PAGE_SIZE - 1U);
            region = region->next;
        } else {
            break;
        }
    }
    if (aspace->user_limit != 0U && base + length > aspace->user_limit) status = K_ERR_NO_MEMORY;
    spin_unlock(&aspace->lock);
    if (status == K_OK) *out_base = (uintptr_t)base;
    return status;
}

/* The highest place for length bytes from start up to end. 0: there is none */
static uintptr_t highest_place(uintptr_t start, uintptr_t end, size_t length) {
    while (end > start && end - start >= length) {
        const uintptr_t place = end - length;
        const hal_mm_range_t *range = kernel_range_in(place, length);
        if (!range) return place;
        end = (uintptr_t)range->start;
    }
    return 0U;
}

bool aspace_check_overlap(address_space_t *aspace, uint64_t base, uint64_t length) {
    if (!aspace || length == 0) return true; // Invalid query
    uintptr_t end = base + length;
    if (end <= base) return true; // Overflow

    vm_region_t *curr = aspace->regions_tree_root;
    while (curr != NULL) {
        if (range_overlaps(base, end, curr->base, curr->base + curr->length)) {
            return true;
        }
        if (curr->left != NULL && curr->left->max_end > base) {
             curr = curr->left;
        } else {
             curr = curr->right;
        }
    }
    return false;
}

vm_region_t *aspace_lookup_region(address_space_t *aspace, uintptr_t va) {
    /* Redirected to canonical index lookup in Phase 6 */
    // return vm_region_index_lookup(aspace, va); // Avoid circularity for now

    if (!aspace) return NULL;

    vm_region_t *curr = aspace->regions_tree_root;
    while (curr != NULL) {
        if (va >= curr->base && va < curr->base + curr->length) {
            return curr;
        }
        if (va < curr->base) {
            curr = curr->left;
        } else {
            curr = curr->right;
        }
    }
    return NULL;
}

int aspace_find_region(address_space_t *aspace, uint64_t vaddr, vm_region_t **out_region) {
    vm_region_t *r = aspace_lookup_region(aspace, vaddr);
    if (r) {
        if (out_region) *out_region = r;
        return K_OK;
    }
    return K_ERR_NOT_FOUND;
}

// Lifecycle hardening APIs
kstatus_t aspace_activate_on_cpu(address_space_t *aspace, uint32_t cpu_id) {
    if (!aspace) return K_ERR_INVALID_ARG;
    if (cpu_id >= BHARAT_MAX_CPUS) return K_ERR_INVALID_ARG;

    spin_lock(&aspace->lock);
    if (aspace->state == ASPACE_STATE_DESTROYED || aspace->state == ASPACE_STATE_DYING || aspace->state == ASPACE_STATE_POISONED) {
        spin_unlock(&aspace->lock);
        return K_ERR_BAD_STATE;
    }

    aspace->state = ASPACE_STATE_ACTIVE;
    atomic64_fetch_and_or(&aspace->active_mask, (1ULL << cpu_id));
    spin_unlock(&aspace->lock);
    return K_OK;
}

kstatus_t aspace_deactivate_on_cpu(address_space_t *aspace, uint32_t cpu_id) {
    if (!aspace) return K_ERR_INVALID_ARG;
    if (cpu_id >= BHARAT_MAX_CPUS) return K_ERR_INVALID_ARG;

    // We don't necessarily lock here if we want it to be fast during switch,
    // but the requirement said to use named APIs.
    atomic64_fetch_and_and(&aspace->active_mask, ~(1ULL << cpu_id));

    // If mask is empty and state was active, we could potentially move it back to created,
    // but typically it stays ACTIVE once it has been used.

    return K_OK;
}

void aspace_mark_poisoned(address_space_t *aspace) {
    if (!aspace) return;
    spin_lock(&aspace->lock);
    aspace->state = ASPACE_STATE_POISONED;
    spin_unlock(&aspace->lock);
}

uint64_t aspace_get_active_mask(address_space_t *aspace) {
    if (!aspace) return 0;
    return atomic64_load_ptr(&aspace->active_mask);
}

uint64_t aspace_next_tlb_generation(address_space_t *aspace) {
    if (!aspace) return 0;
    return atomic64_fetch_and_add_ptr(&aspace->tlb_gen, 1) + 1U;
}

bool aspace_is_valid_for_tlb(address_space_t *aspace) {
    if (!aspace) return false;
    aspace_state_t state = __atomic_load_n(&aspace->state, __ATOMIC_ACQUIRE);
    return (state == ASPACE_STATE_ACTIVE || state == ASPACE_STATE_CREATED);
}

vm_object_t *aspace_lookup_object(address_space_t *aspace, uintptr_t va, vm_region_t **out_region, uint64_t *out_object_offset) {
    vm_region_t *r = aspace_lookup_region(aspace, va);
    if (!r || !r->object) return NULL;

    if (out_region) *out_region = r;
    if (out_object_offset) {
        *out_object_offset = r->object_offset + (uint64_t)(va - r->base);
    }
    return r->object;
}

static int insert_region_sorted(address_space_t *aspace, vm_region_t *new_region) {
    if (!aspace->regions) {
        aspace->regions = new_region;
        new_region->prev = NULL;
        new_region->next = NULL;

        tree_insert(aspace, new_region);
        aspace->region_count++;
        return K_OK;
    }

    vm_region_t *curr = aspace->regions;
    vm_region_t *prev = NULL;

    while (curr && curr->base < new_region->base) {
        prev = curr;
        curr = curr->next;
    }

    new_region->next = curr;
    new_region->prev = prev;

    if (prev) {
        prev->next = new_region;
    } else {
        aspace->regions = new_region;
    }

    if (curr) {
        curr->prev = new_region;
    }
    tree_insert(aspace, new_region);

    aspace->region_count++;
    return K_OK;
}

int aspace_region_reserve(address_space_t *aspace, uintptr_t base, size_t length, uint32_t prot, uint32_t map_flags, vm_inherit_t inherit, vm_region_t **out_region) {
    if (!aspace || length == 0) return K_ERR_INVALID_ARG;
    if (aspace->state == ASPACE_STATE_DYING || aspace->state == ASPACE_STATE_DESTROYED || aspace->state == ASPACE_STATE_POISONED) return K_ERR_BAD_STATE;

    base = base & ~(PAGE_SIZE - 1);
    length = (length + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);

    if (base + length <= base) return K_ERR_OVERFLOW; // Overflow
    if ((prot & VM_PROT_USER) != 0U && kernel_range_in(base, length)) return K_ERR_DENIED;

    spin_lock(&aspace->lock);

    if (aspace_check_overlap(aspace, base, length)) {
        spin_unlock(&aspace->lock);
        return K_ERR_VM_ALREADY_MAPPED;
    }

    kstatus_t status;
    vm_region_t *region = region_alloc(aspace, &status);
    if (!region) {
        spin_unlock(&aspace->lock);
        return status;
    }

    region->base = base;
    region->length = length;
    region->prot = prot;
    region->map_flags = map_flags;
    region->region_flags = 0;
    region->inherit = inherit;
    region->object = NULL;
    region->object_offset = 0;

    insert_region_sorted(aspace, region);

    spin_unlock(&aspace->lock);

    if (out_region) *out_region = region;
    return K_OK;
}

int aspace_region_attach(address_space_t *aspace, uintptr_t base, size_t length, uint32_t prot, uint32_t map_flags, vm_inherit_t inherit, vm_object_t *object, uint64_t object_offset, vm_region_t **out_region) {
    if (!aspace || length == 0) return K_ERR_INVALID_ARG;
    if (aspace->state == ASPACE_STATE_DYING || aspace->state == ASPACE_STATE_DESTROYED || aspace->state == ASPACE_STATE_POISONED) return K_ERR_BAD_STATE;

    base = base & ~(PAGE_SIZE - 1);
    length = (length + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);

    if (base + length <= base) return K_ERR_OVERFLOW; // Overflow
    if ((prot & VM_PROT_USER) != 0U && kernel_range_in(base, length)) return K_ERR_DENIED;

    spin_lock(&aspace->lock);

    if (aspace_check_overlap(aspace, base, length)) {
        spin_unlock(&aspace->lock);
        return K_ERR_VM_ALREADY_MAPPED;
    }

    kstatus_t status;
    vm_region_t *region = region_alloc(aspace, &status);
    if (!region) {
        spin_unlock(&aspace->lock);
        return status;
    }

    if (object) {
        vm_object_retain(object);
    }

    region->base = base;
    region->length = length;
    region->prot = prot;
    region->map_flags = map_flags;
    region->region_flags = 0;
    region->inherit = inherit;
    region->object = object;
    region->object_offset = object_offset;

    insert_region_sorted(aspace, region);

    spin_unlock(&aspace->lock);

    if (out_region) *out_region = region;
    return K_OK;
}

int aspace_region_detach(address_space_t *aspace, uintptr_t base) {
    if (!aspace) return K_ERR_INVALID_ARG;
    if (aspace->state == ASPACE_STATE_DYING || aspace->state == ASPACE_STATE_DESTROYED || aspace->state == ASPACE_STATE_POISONED) return K_ERR_BAD_STATE;

    base = base & ~(PAGE_SIZE - 1);

    spin_lock(&aspace->lock);

    vm_region_t *curr = aspace->regions;
    while (curr) {
        if (curr->base == base) {
            if (!list_empty(&curr->pages)) {
                spin_unlock(&aspace->lock);
                return K_ERR_BUSY; /* the program can still reach them */
            }
            tree_remove(aspace, curr);

            if (curr->prev) curr->prev->next = curr->next;
            else aspace->regions = curr->next;
            if (curr->next) curr->next->prev = curr->prev;

            aspace->region_count--;

            if (curr->object) {
                vm_object_release(curr->object);
            }

            region_free(aspace, curr);
            spin_unlock(&aspace->lock);
            return K_OK;
        }
        curr = curr->next;
    }

    spin_unlock(&aspace->lock);
    return K_ERR_NOT_FOUND;
}

int aspace_clone(address_space_t *src, address_space_t **out_clone, uint32_t clone_flags) {
    if (!src || !out_clone) return K_ERR_INVALID_ARG;
    if (src->state == ASPACE_STATE_DYING || src->state == ASPACE_STATE_DESTROYED || src->state == ASPACE_STATE_POISONED) return K_ERR_BAD_STATE;

    address_space_t *dst = NULL;
    int ret = aspace_create(&dst, clone_flags);
    if (ret != K_OK) return ret;

    spin_lock(&src->lock);

    vm_region_t *curr = src->regions;
    while (curr) {
        if (curr->inherit != VM_INHERIT_NONE) {
            kstatus_t status;
            vm_region_t *new_region = region_alloc(dst, &status);
            if (!new_region) {
                spin_unlock(&src->lock);
                aspace_destroy(dst);
                return status;
            }

            new_region->base = curr->base;
            new_region->length = curr->length;
            new_region->prot = curr->prot;
            new_region->map_flags = curr->map_flags;
            new_region->region_flags = curr->region_flags;
            new_region->inherit = curr->inherit;
            new_region->object = curr->object;
            new_region->object_offset = curr->object_offset;

            if (new_region->object) {
                vm_object_retain(new_region->object);
            }

            insert_region_sorted(dst, new_region);
        }
        curr = curr->next;
    }

    spin_unlock(&src->lock);

    *out_clone = dst;
    return K_OK;
}

// ============================================================================
// Legacy placeholders
// ============================================================================

int aspace_map_region(address_space_t *aspace, uint64_t vaddr_hint, uint64_t length, uint32_t prot, uint32_t map_flags, vm_object_t *object, uint64_t object_offset, uint64_t *out_vaddr) {
    if (!aspace) return K_ERR_INVALID_ARG;
    if (aspace->state == ASPACE_STATE_DYING || aspace->state == ASPACE_STATE_DESTROYED || aspace->state == ASPACE_STATE_POISONED) return K_ERR_BAD_STATE;
    // Basic wrapper to map legacy calls to the new attach logic.
    // If vaddr_hint is 0, we'd normally search for a hole. In the new logic, attach requires base.
    // TODO(PR3.1-TRANSITION): Support dynamic vaddr allocation rather than forcing hardcoded hints
    if (vaddr_hint == 0) {
        return K_ERR_UNSUPPORTED; // Not fully supported by legacy adapter
    }

    vm_region_t *r = NULL;
    int ret = aspace_region_attach(aspace, vaddr_hint, length, prot, map_flags, VM_INHERIT_COPY_META, object, object_offset, &r);
    if (ret == K_OK && out_vaddr) *out_vaddr = vaddr_hint;
    return ret;
}

int aspace_unmap_region(address_space_t *aspace, uint64_t base, uint64_t length) {
    if (!aspace) return K_ERR_INVALID_ARG;
    if (aspace->state == ASPACE_STATE_DYING || aspace->state == ASPACE_STATE_DESTROYED || aspace->state == ASPACE_STATE_POISONED) return K_ERR_BAD_STATE;
    (void)length; // Assume unmapping the whole region matched by base
    return aspace_region_detach(aspace, base);
}

int aspace_protect_region(address_space_t *aspace, uint64_t base, uint64_t length, uint32_t new_prot) {
    if (!aspace) return K_ERR_INVALID_ARG;
    if (aspace->state == ASPACE_STATE_DYING || aspace->state == ASPACE_STATE_DESTROYED || aspace->state == ASPACE_STATE_POISONED) return K_ERR_BAD_STATE;
    (void)length;
    vm_region_t *r = aspace_lookup_region(aspace, base);
    if (r) {
        if ((r->region_flags & VM_REGION_FLAG_READ_ONLY) != 0U && (new_prot & VM_PROT_WRITE) != 0U) {
            return K_ERR_DENIED;
        }
        r->prot = new_prot;
        return K_OK;
    }
    return K_ERR_NOT_FOUND;
}


static kstatus_t map_region(address_space_t *aspace, const vm_map_request_t *request, uintptr_t *result) {
    if (aspace->state == ASPACE_STATE_DYING || aspace->state == ASPACE_STATE_DESTROYED || aspace->state == ASPACE_STATE_POISONED) return K_ERR_BAD_STATE;

    vm_object_t *obj = request->object;
    vm_region_t *r = NULL;
    if (!obj && request->type == VM_MAP_TYPE_ANON) {
        const uintptr_t base = request->hint & ~(uintptr_t)(PAGE_SIZE - 1U);
        const size_t length = (request->length + PAGE_SIZE - 1U) & ~(size_t)(PAGE_SIZE - 1U);
        kstatus_t status = demand_region_reserve(aspace, base, length, request->prot,
                                                 request->flags, VM_INHERIT_COPY_META, &r);
        if (status == K_OK) *result = r->base;
        return status;
    }

    int ret = aspace_region_attach(aspace, request->hint, request->length, request->prot, request->flags, VM_INHERIT_COPY_META, obj, request->object_offset, &r);

    if (ret == K_OK) {
        *result = r->base;
    }
    return (kstatus_t)ret;
}

kstatus_t vm_map_region(address_space_t *aspace, const vm_map_request_t *request, uintptr_t *result) {
    if (!aspace || !request || !result) return K_ERR_INVALID_ARG;
    const uint32_t begun = aspace_begin_change(aspace);
    const kstatus_t status = map_region(aspace, request, result);
    aspace_end_change(aspace, begun);
    return status;
}

kstatus_t vm_find_free_range(address_space_t *aspace, size_t length, uintptr_t *out_base) {
    if (!aspace || !out_base || length == 0U || length > (size_t)-1 - 3U * PAGE_SIZE)
        return K_ERR_INVALID_ARG;
    const size_t needed = ((length + PAGE_SIZE - 1U) & ~(size_t)(PAGE_SIZE - 1U)) + 2U * PAGE_SIZE;

    spin_lock(&aspace->lock);
    /* The list is sorted, so the last gap that is large enough is the highest. */
    uintptr_t gap_start = (uintptr_t)aspace->user_base;
    uintptr_t found = 0;
    for (const vm_region_t *region = aspace->regions; region; region = region->next) {
        const uintptr_t place = highest_place(gap_start, region->base, needed);
        if (place != 0U) found = place + PAGE_SIZE;
        const uintptr_t region_end = region->base + region->length;
        if (region_end > gap_start) gap_start = region_end;
    }
    const uintptr_t range_end = (uintptr_t)((aspace->user_limit + 1ULL) & ~(uint64_t)(PAGE_SIZE - 1U));
    const uintptr_t place = highest_place(gap_start, range_end, needed);
    if (place != 0U) found = place + PAGE_SIZE;
    spin_unlock(&aspace->lock);

    if (found == 0U) return K_ERR_NO_MEMORY;
    *out_base = found;
    return K_OK;
}

static int aspace_split_region(address_space_t *aspace, vm_region_t *r, uintptr_t split_addr) {
    if (split_addr <= r->base || split_addr >= r->base + r->length) return K_ERR_INVALID_ARG;

    kstatus_t status;
    vm_region_t *new_r = region_alloc(aspace, &status);
    if (!new_r) return status;

    new_r->base = split_addr;
    new_r->length = r->base + r->length - split_addr;
    new_r->prot = r->prot;
    new_r->map_flags = r->map_flags;
    new_r->region_flags = r->region_flags;
    new_r->inherit = r->inherit;
    new_r->object = r->object;
    new_r->object_offset = r->object_offset + (split_addr - r->base);

    if (new_r->object) {
        vm_object_retain(new_r->object);
    }

    r->length = split_addr - r->base;
    demand_region_split(r, new_r);

    insert_region_sorted(aspace, new_r);
    return K_OK;
}

/* Afterwards no region crosses either end of the range */
static kstatus_t aspace_split_at_ends(address_space_t *aspace, uintptr_t start, uintptr_t end) {
    const uintptr_t ends[2] = {start, end};
    int status = K_OK;
    spin_lock(&aspace->lock);
    for (uint32_t i = 0; i < 2U && status == K_OK; ++i) {
        vm_region_t *region = aspace_lookup_region(aspace, ends[i]);
        if (region && region->base != ends[i]) {
            status = aspace_split_region(aspace, region, ends[i]);
        }
    }
    spin_unlock(&aspace->lock);
    return (kstatus_t)status;
}

static bool region_is_in(const vm_region_t *region, uintptr_t start, uintptr_t end) {
    return region->base >= start && region->base < end;
}

static void region_unlink(address_space_t *aspace, vm_region_t *region) {
    tree_remove(aspace, region);
    if (region->prev) region->prev->next = region->next;
    else aspace->regions = region->next;
    if (region->next) region->next->prev = region->prev;
    aspace->region_count--;
    region_free(aspace, region);
}

static kstatus_t unmap_regions(address_space_t *aspace, uintptr_t address, size_t length) {
    if (aspace->state == ASPACE_STATE_DYING || aspace->state == ASPACE_STATE_DESTROYED || aspace->state == ASPACE_STATE_POISONED) return K_ERR_BAD_STATE;

    uintptr_t end_addr = address + length;
    address = address & ~(PAGE_SIZE - 1);
    end_addr = (end_addr + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    length = end_addr - address;

    /* Mappings made through a capability go as a whole or not at all */
    kstatus_t ended = cap_access_end(aspace, address, length);
    if (ended != K_OK && ended != K_ERR_NOT_FOUND) return ended;

    kstatus_t status = aspace_split_at_ends(aspace, address, end_addr);
    if (status != K_OK) return status;

    vm_region_t *region = aspace->regions;
    while (region) {
        const bool demand = (region->region_flags & VM_REGION_FLAG_DEMAND) != 0U;
        if (!region_is_in(region, address, end_addr)) {
            region = region->next;
            continue;
        }
        /* Without the lock, because this waits for other CPUs and may pause. The next region is
         * read after that. */
        if (demand) {
            status = demand_region_close(aspace, region);
            if (status != K_OK) return status;
        }
        spin_lock(&aspace->lock);
        vm_region_t *next = region->next;
        if (region->object) vm_object_release(region->object);
        if (aspace->prot_domain && !demand)
            prot_domain_unmap_region(aspace->prot_domain, region->base, region->length);
        region_unlink(aspace, region);
        spin_unlock(&aspace->lock);
        region = next;
    }
    return K_OK;
}

kstatus_t vm_unmap_region(address_space_t *aspace, uintptr_t address, size_t length) {
    if (!aspace || length == 0) return K_ERR_INVALID_ARG;
    const uint32_t begun = aspace_begin_change(aspace);
    const kstatus_t status = unmap_regions(aspace, address, length);
    aspace_end_change(aspace, begun);
    return status;
}

static kstatus_t choose_copied(address_space_t *aspace, uintptr_t address, size_t length,
                               uint32_t set, uint32_t clear) {
    const uint32_t choices = VM_REGION_FLAG_NOT_COPIED | VM_REGION_FLAG_COPIED_EMPTY;
    if (!aspace || length == 0U || (address & (PAGE_SIZE - 1U)) != 0U ||
        length > (uintptr_t)-1 - address - (PAGE_SIZE - 1U) || ((set | clear) & ~choices) != 0U)
        return K_ERR_INVALID_ARG;
    if (aspace->state == ASPACE_STATE_DYING || aspace->state == ASPACE_STATE_DESTROYED || aspace->state == ASPACE_STATE_POISONED) return K_ERR_BAD_STATE;
    const uintptr_t end = (address + length + PAGE_SIZE - 1U) & ~(uintptr_t)(PAGE_SIZE - 1U);
    /* What belongs to a capability can be left out, but nothing takes its place */
    for (const vm_region_t *region = aspace->regions; region; region = region->next)
        if ((set & VM_REGION_FLAG_COPIED_EMPTY) != 0U && region->object && region->base < end &&
            address < region->base + region->length) return K_ERR_INVALID_ARG;

    kstatus_t status = aspace_split_at_ends(aspace, address, end);
    if (status != K_OK) return status;
    uintptr_t done = address;
    bool has_gap = false;
    spin_lock(&aspace->lock);
    for (vm_region_t *region = aspace->regions; region; region = region->next) {
        if (!region_is_in(region, address, end) ||
            (region->region_flags & VM_REGION_FLAG_CLOSING) != 0U) continue;
        has_gap = has_gap || region->base != done;
        done = region->base + region->length;
        region->region_flags = (region->region_flags & ~clear) | set;
    }
    spin_unlock(&aspace->lock);
    return has_gap || done != end ? K_ERR_NOT_FOUND : K_OK;
}

kstatus_t vm_choose_copied(address_space_t *aspace, uintptr_t address, size_t length, uint32_t set,
                           uint32_t clear) {
    const uint32_t begun = aspace_begin_change(aspace);
    const kstatus_t status = choose_copied(aspace, address, length, set, clear);
    aspace_end_change(aspace, begun);
    return status;
}

static kstatus_t protect_regions(address_space_t *aspace, uintptr_t address, size_t length,
                                 uint32_t protection) {
    if (aspace->state == ASPACE_STATE_DYING || aspace->state == ASPACE_STATE_DESTROYED || aspace->state == ASPACE_STATE_POISONED) return K_ERR_BAD_STATE;

    uintptr_t end_addr = address + length;
    address = address & ~(PAGE_SIZE - 1);
    end_addr = (end_addr + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);

    kstatus_t status = aspace_split_at_ends(aspace, address, end_addr);
    if (status != K_OK) return status;
    /* Without the lock, because this waits for other CPUs */
    for (vm_region_t *region = aspace->regions; region; region = region->next) {
        if (!region_is_in(region, address, end_addr) ||
            (region->region_flags & VM_REGION_FLAG_DEMAND) == 0U) continue;
        status = demand_region_protect(aspace, region, protection);
        if (status != K_OK) return status;
    }

    spin_lock(&aspace->lock);

    vm_region_t *curr = aspace->regions;
    while (curr) {
        vm_region_t *next = curr->next;
        if (region_is_in(curr, address, end_addr) &&
            (curr->region_flags & VM_REGION_FLAG_DEMAND) == 0U) {
            if ((curr->region_flags & VM_REGION_FLAG_READ_ONLY) != 0U &&
                (protection & VM_PROT_WRITE) != 0U) {
                spin_unlock(&aspace->lock);
                return K_ERR_DENIED;
            }
            curr->prot = protection;

            if (aspace->prot_domain) {
                prot_domain_protect_region(aspace->prot_domain, curr->base, curr->length, protection);
            }
        }
        curr = next;
    }

    spin_unlock(&aspace->lock);
    return K_OK;
}

kstatus_t vm_protect_region(address_space_t *aspace, uintptr_t address, size_t length, uint32_t protection) {
    if (!aspace || length == 0) return K_ERR_INVALID_ARG;
    const uint32_t begun = aspace_begin_change(aspace);
    const kstatus_t status = protect_regions(aspace, address, length, protection);
    aspace_end_change(aspace, begun);
    return status;
}
