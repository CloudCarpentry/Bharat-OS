#include "mm/prot_domain.h"
#include "../../include/mm/prot_domain.h"
#include "../../include/hal/hal_pt.h"
#include "../../include/hal/hal_mpu.h"
#include "../../include/arch/arch_caps.h"
#include "bharat/cpu_local.h"
#include "hal/hal.h"
#include "hal/hal_mm.h"
#include "panic.h"
#include "hal/hal_mpa.h"
#include "console/console_core.h"
#include "kernel/status.h"
#include "mm.h"
#include "mm/mem_account.h"
#include "atomic.h"
#include "arch/cpu_relax.h"
#include "hal/hal_ipi.h"
#include "time/ktime.h"
#include <stddef.h>

static prot_domain_ops_t* active_backend = NULL;
static prot_mode_t active_mode = PROT_MODE_NONE;

#include "slab.h"

hal_mpu_ops_t *active_hal_mpu = NULL;
void hal_mpu_register_ops(hal_mpu_ops_t *ops) {
    active_hal_mpu = ops;
}

/* Boards without region protection leave active_hal_mpu empty, and then no
 * protection domain can be created. */
__attribute__((weak)) void hal_mpu_init(void) {}

// Forward declarations of ops
static prot_domain_ops_t mmu_full_backend_ops;
static prot_domain_ops_t mmu_lite_backend_ops;
static prot_domain_ops_t mpu_backend_ops;
static prot_domain_ops_t prot_none_ops;

// ---------------------------------------------------------------------------
// 1. MMU_FULL Backend Realization
// ---------------------------------------------------------------------------
static int mmu_full_create(prot_domain_t** out_domain) {
    prot_domain_t* domain = (prot_domain_t*)kmalloc(sizeof(prot_domain_t));
    if (!domain) return K_ERR_NO_MEMORY;
    domain->mode = PROT_MODE_MMU_FULL;
    domain->ops = &mmu_full_backend_ops;

    if (active_hal_pt) {
        extern phys_addr_t vmm_get_kernel_root(void);
        domain->backend_state = (void*)(uintptr_t)hal_pt_create_address_space(vmm_get_kernel_root());
        if (!domain->backend_state) {
            kfree(domain);
            return K_ERR_NO_MEMORY;
        }
    } else {
        kfree(domain);
        return K_ERR_UNSUPPORTED;
    }
    *out_domain = domain;
    return K_OK;
}

static void mmu_full_destroy(prot_domain_t* domain) {
    if (domain) {
        if (active_hal_pt && domain->backend_state) {
            hal_pt_destroy_address_space((phys_addr_t)(uintptr_t)domain->backend_state);
        }
        kfree(domain);
    }
}

static int mmu_full_activate(prot_domain_t* domain) {
    if (!domain || !domain->backend_state) {
        return K_ERR_BAD_STATE;
    }
    if (active_mem_protect && active_mem_protect->cpu_ops.set_root) {
        active_mem_protect->cpu_ops.set_root((phys_addr_t)(uintptr_t)domain->backend_state);
        return K_OK;
    }
    return K_ERR_UNSUPPORTED;
}

static int mmu_full_map_region(prot_domain_t* domain, uintptr_t vaddr, uintptr_t paddr, size_t size, uint32_t flags) {
    if (active_hal_pt && domain && domain->backend_state) {
        return hal_pt_map_range((phys_addr_t)(uintptr_t)domain->backend_state, vaddr, paddr, size, flags);
    }
    return K_ERR_UNSUPPORTED;
}

static int mmu_full_unmap_region(prot_domain_t* domain, uintptr_t vaddr, size_t size) {
    if (active_hal_pt && domain && domain->backend_state) {
        return hal_pt_unmap_range((phys_addr_t)(uintptr_t)domain->backend_state, vaddr, size);
    }
    return K_ERR_UNSUPPORTED;
}

static int mmu_full_protect_region(prot_domain_t* domain, uintptr_t vaddr, size_t size, uint32_t flags) {
    if (active_hal_pt && domain && domain->backend_state) {
        return hal_pt_protect_range((phys_addr_t)(uintptr_t)domain->backend_state, vaddr, size, flags);
    }
    return K_ERR_UNSUPPORTED;
}

static int mmu_full_query_region(prot_domain_t* domain, uintptr_t vaddr, uintptr_t* paddr, uint32_t* flags) {
    if (active_hal_pt && domain && domain->backend_state) {
        size_t mapped_size;
        phys_addr_t pa;
        int res = hal_pt_query_mapping((phys_addr_t)(uintptr_t)domain->backend_state, vaddr, &pa, &mapped_size, flags);
        if (res == 0 && paddr) {
            *paddr = (uintptr_t)pa;
        }
        return res;
    }
    return K_ERR_UNSUPPORTED;
}

static prot_domain_ops_t mmu_full_backend_ops = {
    .create = mmu_full_create,
    .destroy = mmu_full_destroy,
    .activate = mmu_full_activate,
    .map_region = mmu_full_map_region,
    .unmap_region = mmu_full_unmap_region,
    .protect_region = mmu_full_protect_region,
    .query_region = mmu_full_query_region,
};

// ---------------------------------------------------------------------------
// 2. MMU_LITE Backend Realization
// ---------------------------------------------------------------------------
static int mmu_lite_create(prot_domain_t** out_domain) {
    prot_domain_t* domain = (prot_domain_t*)kmalloc(sizeof(prot_domain_t));
    if (!domain) return K_ERR_NO_MEMORY;
    domain->mode = PROT_MODE_MMU_LITE;
    domain->ops = &mmu_lite_backend_ops;
    domain->backend_state = NULL;

    if (active_hal_pt) {
        extern phys_addr_t vmm_get_kernel_root(void);
        domain->backend_state = (void*)(uintptr_t)hal_pt_create_address_space(vmm_get_kernel_root());
    } else {
        kfree(domain);
        return K_ERR_UNSUPPORTED;
    }
    *out_domain = domain;
    return K_OK;
}

static void mmu_lite_destroy(prot_domain_t* domain) {
    if (domain) {
        if (active_hal_pt && domain->backend_state) {
            hal_pt_destroy_address_space((phys_addr_t)(uintptr_t)domain->backend_state);
        }
        kfree(domain);
    }
}

static int mmu_lite_activate(prot_domain_t* domain) {
    if (!domain || !domain->backend_state) {
        return K_ERR_BAD_STATE;
    }
    if (active_mem_protect && active_mem_protect->cpu_ops.set_root) {
        active_mem_protect->cpu_ops.set_root((phys_addr_t)(uintptr_t)domain->backend_state);
        return K_OK;
    }
    return K_ERR_UNSUPPORTED;
}

static int mmu_lite_map_region(prot_domain_t* domain, uintptr_t vaddr, uintptr_t paddr, size_t size, uint32_t flags) {
    if (size % 4096 != 0 || vaddr % 4096 != 0 || paddr % 4096 != 0) {
        return K_ERR_INVALID_ARG;
    }
    if (active_hal_pt && domain && domain->backend_state) {
        return hal_pt_map_range((phys_addr_t)(uintptr_t)domain->backend_state, vaddr, paddr, size, flags);
    }
    return K_ERR_UNSUPPORTED;
}

static int mmu_lite_unmap_region(prot_domain_t* domain, uintptr_t vaddr, size_t size) {
    if (size % 4096 != 0 || vaddr % 4096 != 0) {
        return K_ERR_INVALID_ARG;
    }
    if (active_hal_pt && domain && domain->backend_state) {
        return hal_pt_unmap_range((phys_addr_t)(uintptr_t)domain->backend_state, vaddr, size);
    }
    return K_ERR_UNSUPPORTED;
}

static int mmu_lite_protect_region(prot_domain_t* domain, uintptr_t vaddr, size_t size, uint32_t flags) {
    if (size % 4096 != 0 || vaddr % 4096 != 0) {
        return K_ERR_INVALID_ARG;
    }
    if (active_hal_pt && domain && domain->backend_state) {
        return hal_pt_protect_range((phys_addr_t)(uintptr_t)domain->backend_state, vaddr, size, flags);
    }
    return K_ERR_UNSUPPORTED;
}

static int mmu_lite_query_region(prot_domain_t* domain, uintptr_t vaddr, uintptr_t* paddr, uint32_t* flags) {
    if (vaddr % 4096 != 0) {
        return K_ERR_INVALID_ARG;
    }
    if (active_hal_pt && domain && domain->backend_state) {
        size_t mapped_size;
        phys_addr_t pa;
        int res = hal_pt_query_mapping((phys_addr_t)(uintptr_t)domain->backend_state, vaddr, &pa, &mapped_size, flags);
        if (res == 0 && paddr) {
            *paddr = (uintptr_t)pa;
        }
        return res;
    }
    return K_ERR_UNSUPPORTED;
}

static prot_domain_ops_t mmu_lite_backend_ops = {
    .create = mmu_lite_create,
    .destroy = mmu_lite_destroy,
    .activate = mmu_lite_activate,
    .map_region = mmu_lite_map_region,
    .unmap_region = mmu_lite_unmap_region,
    .protect_region = mmu_lite_protect_region,
    .query_region = mmu_lite_query_region,
};

// ---------------------------------------------------------------------------
// 3. MPU Backend Realization
// ---------------------------------------------------------------------------
#define MAX_MPU_DOMAINS_REGIONS 16

typedef struct {
    uintptr_t vaddr;
    uintptr_t paddr;
    size_t size;
    uint32_t flags;
    int region_id;
    bool active;
} mpu_domain_region_t;

typedef struct {
    mpu_domain_region_t regions[MAX_MPU_DOMAINS_REGIONS];
    int count;
} mpu_domain_state_t;

/* The domain whose regions each CPU's protection hardware holds. Only the CPU
 * itself writes its entry; region registers cannot be reached from another CPU. */
static prot_domain_t *g_mpu_loaded[MAX_CPUS];

static uint32_t mpu_region_slots(void) {
    const hal_mpu_caps_t *caps =
        active_hal_mpu->get_caps ? active_hal_mpu->get_caps() : NULL;
    return (caps && caps->max_regions < MAX_MPU_DOMAINS_REGIONS)
               ? caps->max_regions : MAX_MPU_DOMAINS_REGIONS;
}

bool prot_domain_needs_powers_of_two(void) {
    const hal_mpu_caps_t *caps =
        active_hal_mpu && active_hal_mpu->get_caps ? active_hal_mpu->get_caps() : NULL;
    return !caps || caps->requires_power_of_two_size; /* these fit everywhere */
}

static bool mpu_loaded_here(const prot_domain_t *domain) {
    return __atomic_load_n(&g_mpu_loaded[hal_cpu_get_id()], __ATOMIC_RELAXED) == domain;
}

/* How often other CPUs asked this one to read its domain again, and the request it has
 * done last. Only the CPU itself writes the second. */
static uint32_t g_mpu_reload_asked[MAX_CPUS];
static uint32_t g_mpu_reload_done[MAX_CPUS];
#define MPU_RELOAD_TIMEOUT_NS (30U * BH_KTIME_NS_PER_MS)

static bool mpu_loaded_elsewhere(const prot_domain_t *domain) {
    for (uint32_t cpu = 0; cpu < MAX_CPUS; ++cpu) {
        if (cpu != hal_cpu_get_id() &&
            __atomic_load_n(&g_mpu_loaded[cpu], __ATOMIC_ACQUIRE) == domain) {
            return true;
        }
    }
    return false;
}

static int mpu_disable_all(void);

/* The regions of one domain as they are now. First closes what is gone. */
static int mpu_reload(const mpu_domain_state_t *state) {
    const uint32_t slots = mpu_region_slots();
    for (uint32_t i = 0; i < slots; ++i) {
        if (__atomic_load_n(&state->regions[i].active, __ATOMIC_ACQUIRE)) continue;
        int ret = active_hal_mpu->disable_region(i);
        if (ret != K_OK) return ret;
    }
    for (uint32_t i = 0; i < slots; ++i) {
        const mpu_domain_region_t *region = &state->regions[i];
        if (!__atomic_load_n(&region->active, __ATOMIC_ACQUIRE)) continue;
        int ret = active_hal_mpu->program_region(
            (uint32_t)region->region_id, region->paddr, region->size,
            __atomic_load_n(&region->flags, __ATOMIC_RELAXED));
        if (ret != K_OK) return ret;
    }
    return K_OK;
}

void prot_domain_serve_reload(void) {
    const uint32_t cpu = hal_cpu_get_id();
    if (__atomic_load_n(&g_mpu_reload_asked[cpu], __ATOMIC_ACQUIRE) == g_mpu_reload_done[cpu]) {
        return;
    }
    hal_irq_state_t irq_state = hal_irq_save_disable();
    const uint32_t asked = __atomic_load_n(&g_mpu_reload_asked[cpu], __ATOMIC_SEQ_CST);
    const prot_domain_t *domain = __atomic_load_n(&g_mpu_loaded[cpu], __ATOMIC_RELAXED);
    /* With every region closed the program faults, which is safe */
    if (domain && mpu_reload(domain->backend_state) != K_OK && mpu_disable_all() != K_OK) {
        kernel_panic("cannot close a region that another CPU removed");
    }
    __atomic_store_n(&g_mpu_reload_done[cpu], asked, __ATOMIC_RELEASE);
    hal_irq_restore(irq_state);
}

/* Returns K_OK once no other CPU can use what the caller has just taken out of the domain.
 * Region registers cannot be reached from here, so each CPU that has the domain loaded is
 * interrupted. One that loads it later finds the change. */
static int mpu_reload_elsewhere(const prot_domain_t *domain) {
    const uint32_t self = hal_cpu_get_id();
    uint32_t ticket[MAX_CPUS];
    uint64_t waiting = 0;
    smp_mb(); /* pairs with the one in mpu_activate() */
    for (uint32_t cpu = 0; cpu < MAX_CPUS; ++cpu) {
        if (cpu == self || __atomic_load_n(&g_mpu_loaded[cpu], __ATOMIC_ACQUIRE) != domain) continue;
        ticket[cpu] = __atomic_add_fetch(&g_mpu_reload_asked[cpu], 1U, __ATOMIC_SEQ_CST);
        waiting |= 1ULL << cpu;
        hal_ipi_send(cpu, HAL_IPI_TLB_SHOOTDOWN);
    }
    if (waiting == 0U) return K_OK;

    const bh_kdeadline_t deadline = bh_deadline_after_ns(MPU_RELOAD_TIMEOUT_NS);
    for (;;) {
        const bool last = bh_deadline_expired(deadline);
        for (uint32_t cpu = 0; cpu < MAX_CPUS; ++cpu) {
            if ((waiting & (1ULL << cpu)) == 0U) continue;
            const uint32_t done = __atomic_load_n(&g_mpu_reload_done[cpu], __ATOMIC_ACQUIRE);
            if ((int32_t)(done - ticket[cpu]) >= 0 ||
                __atomic_load_n(&g_mpu_loaded[cpu], __ATOMIC_ACQUIRE) != domain) {
                waiting &= ~(1ULL << cpu);
            }
        }
        if (waiting == 0U) return K_OK;
        if (last) return K_ERR_TIMEOUT;
        prot_domain_serve_reload(); /* that CPU may be waiting for this one */
        arch_cpu_relax();
    }
}

static int mpu_disable_all(void) {
    int result = K_OK;
    uint32_t slots = mpu_region_slots();
    for (uint32_t i = 0; i < slots; ++i) {
        int ret = active_hal_mpu->disable_region(i);
        if (ret != K_OK) result = ret;
    }
    return result;
}

static int mpu_create(prot_domain_t** out_domain) {
    if (!active_hal_mpu || !active_hal_mpu->program_region || !active_hal_mpu->disable_region) {
        return K_ERR_UNSUPPORTED;
    }
    prot_domain_t* domain = (prot_domain_t*)kmalloc(sizeof(prot_domain_t));
    if (!domain) return K_ERR_NO_MEMORY;

    mpu_domain_state_t* state = (mpu_domain_state_t*)kmalloc(sizeof(mpu_domain_state_t));
    if (!state) {
        kfree(domain);
        return K_ERR_NO_MEMORY;
    }
    for (int i = 0; i < MAX_MPU_DOMAINS_REGIONS; i++) {
        state->regions[i].active = false;
    }
    state->count = 0;

    domain->mode = PROT_MODE_MPU_ONLY;
    domain->ops = &mpu_backend_ops;
    domain->backend_state = state;
    *out_domain = domain;
    return K_OK;
}

static void mpu_destroy(prot_domain_t* domain) {
    if (domain) {
        if (domain->backend_state) {
            mpu_domain_state_t* state = (mpu_domain_state_t*)domain->backend_state;
            if (mpu_loaded_elsewhere(domain)) {
                kernel_panic("protection domain destroyed while another CPU uses it");
            }
            if (mpu_loaded_here(domain)) {
                if (active_hal_mpu && mpu_disable_all() != K_OK) {
                    kernel_panic("cannot close the regions of a destroyed domain");
                }
                __atomic_store_n(&g_mpu_loaded[hal_cpu_get_id()], NULL, __ATOMIC_RELEASE);
            }
            kfree(state);
        }
        kfree(domain);
    }
}

static int mpu_activate(prot_domain_t* domain) {
    if (!domain || !domain->backend_state) return K_ERR_BAD_STATE;
    if (!active_hal_mpu || !active_hal_mpu->program_region || !active_hal_mpu->disable_region) {
        return K_ERR_UNSUPPORTED;
    }
    mpu_domain_state_t* state = (mpu_domain_state_t*)domain->backend_state;
    prot_domain_t **loaded = &g_mpu_loaded[hal_cpu_get_id()];
    __atomic_store_n(loaded, domain, __ATOMIC_RELEASE);
    smp_mb(); /* from here on, whoever removes a region asks this CPU as well */
    /* Close the previous domain first, so that no mix of the two is ever open */
    int ret = mpu_disable_all();
    if (ret == K_OK) ret = mpu_reload(state);
    if (ret != K_OK) {
        (void)mpu_disable_all();
        __atomic_store_n(loaded, NULL, __ATOMIC_RELEASE);
    }
    return ret;
}

static int mpu_deactivate(prot_domain_t* domain) {
    if (!mpu_loaded_here(domain)) return K_OK;
    int ret = mpu_disable_all();
    if (ret == K_OK) {
        __atomic_store_n(&g_mpu_loaded[hal_cpu_get_id()], NULL, __ATOMIC_RELEASE);
    }
    return ret;
}

static int mpu_map_region(prot_domain_t* domain, uintptr_t vaddr, uintptr_t paddr, size_t size, uint32_t flags) {
    if (!domain || !domain->backend_state) return K_ERR_BAD_STATE;
    if (!active_hal_mpu || !active_hal_mpu->program_region) return K_ERR_UNSUPPORTED;

    /* Regions protect addresses, they do not translate them. */
    if (vaddr != paddr || size == 0 || size - 1 > UINTPTR_MAX - vaddr) return K_ERR_INVALID_ARG;
    mpu_domain_state_t* state = (mpu_domain_state_t*)domain->backend_state;

    // Query capabilities for constraints
    const hal_mpu_caps_t* caps = NULL;
    if (active_hal_mpu->get_caps) {
        caps = active_hal_mpu->get_caps();
    }

    if (caps) {
        if (state->count >= (int)caps->max_regions) {
            return K_ERR_NO_RESOURCES;
        }
        if (caps->requires_power_of_two_size) {
            if (size == 0 || (size & (size - 1)) != 0 || (paddr & (size - 1)) != 0) {
                return K_ERR_INVALID_ARG;
            }
        }
        if (size < caps->min_region_alignment || (vaddr % caps->min_region_alignment) != 0 || (paddr % caps->min_region_alignment) != 0) {
            return K_ERR_INVALID_ARG;
        }
    }

    // Check overlaps in our tracked state
    uintptr_t vlast = vaddr + (size - 1);
    for (int i = 0; i < MAX_MPU_DOMAINS_REGIONS; i++) {
        if (state->regions[i].active) {
            uintptr_t r_vstart = state->regions[i].vaddr;
            uintptr_t r_vlast = r_vstart + (state->regions[i].size - 1);
            if (!(vlast < r_vstart || vaddr > r_vlast)) {
                return K_ERR_VM_ALREADY_MAPPED;
            }
        }
    }

    // Find free slot
    int slot = -1;
    for (int i = 0; i < MAX_MPU_DOMAINS_REGIONS; i++) {
        if (!state->regions[i].active) {
            slot = i;
            break;
        }
    }
    if (slot == -1) return K_ERR_NO_RESOURCES;

    state->regions[slot].vaddr = vaddr;
    state->regions[slot].paddr = paddr;
    state->regions[slot].size = size;
    state->regions[slot].flags = flags;
    state->regions[slot].region_id = slot;
    if (mpu_loaded_here(domain)) {
        int ret = active_hal_mpu->program_region((uint32_t)slot, paddr, size, flags);
        if (ret != K_OK) return ret;
    }
    __atomic_store_n(&state->regions[slot].active, true, __ATOMIC_RELEASE);
    state->count++;
    /* Other threads of the program may run on other CPUs. One that does not answer reads
     * the new region before it runs the program again, so nothing depends on the answer. */
    (void)mpu_reload_elsewhere(domain);

    return K_OK;
}

static int mpu_unmap_region(prot_domain_t* domain, uintptr_t vaddr, size_t size) {
    if (!domain || !domain->backend_state) return K_ERR_BAD_STATE;
    if (!active_hal_mpu || !active_hal_mpu->disable_region) return K_ERR_UNSUPPORTED;

    mpu_domain_state_t* state = (mpu_domain_state_t*)domain->backend_state;
    for (int i = 0; i < MAX_MPU_DOMAINS_REGIONS; i++) {
        if (state->regions[i].active && state->regions[i].vaddr == vaddr && state->regions[i].size == size) {
            /* The memory may be reused as soon as this returns, so the hardware has
             * to be closed now and not at the next switch to this domain. */
            if (mpu_loaded_here(domain)) {
                int ret = active_hal_mpu->disable_region((uint32_t)state->regions[i].region_id);
                if (ret != K_OK) return ret;
            }
            __atomic_store_n(&state->regions[i].active, false, __ATOMIC_RELEASE);
            int ret = mpu_reload_elsewhere(domain);
            if (ret != K_OK) {
                /* Another CPU may still use it, so it is not gone */
                __atomic_store_n(&state->regions[i].active, true, __ATOMIC_RELEASE);
                return ret;
            }
            state->count--;
            return K_OK;
        }
    }
    return K_ERR_NOT_FOUND;
}

static int mpu_protect_region(prot_domain_t* domain, uintptr_t vaddr, size_t size, uint32_t flags) {
    if (!domain || !domain->backend_state) return K_ERR_BAD_STATE;
    if (!active_hal_mpu || !active_hal_mpu->program_region) return K_ERR_UNSUPPORTED;

    mpu_domain_state_t* state = (mpu_domain_state_t*)domain->backend_state;
    for (int i = 0; i < MAX_MPU_DOMAINS_REGIONS; i++) {
        if (state->regions[i].active && state->regions[i].vaddr == vaddr && state->regions[i].size == size) {
            if (mpu_loaded_here(domain)) {
                int ret = active_hal_mpu->program_region(
                    (uint32_t)state->regions[i].region_id, state->regions[i].paddr, size, flags);
                if (ret != K_OK) return ret;
            }
            __atomic_store_n(&state->regions[i].flags, flags, __ATOMIC_RELAXED);
            return mpu_reload_elsewhere(domain);
        }
    }
    return K_ERR_NOT_FOUND;
}

static int mpu_query_region(prot_domain_t* domain, uintptr_t vaddr, uintptr_t* paddr, uint32_t* flags) {
    if (!domain || !domain->backend_state) return K_ERR_BAD_STATE;

    mpu_domain_state_t* state = (mpu_domain_state_t*)domain->backend_state;
    for (int i = 0; i < MAX_MPU_DOMAINS_REGIONS; i++) {
        if (state->regions[i].active) {
            uintptr_t r_vstart = state->regions[i].vaddr;
            uintptr_t r_vend = r_vstart + state->regions[i].size;
            if (vaddr >= r_vstart && vaddr < r_vend) {
                if (paddr) {
                    *paddr = state->regions[i].paddr + (vaddr - r_vstart);
                }
                if (flags) {
                    *flags = state->regions[i].flags;
                }
                return K_OK;
            }
        }
    }
    return K_ERR_NOT_FOUND;
}

static prot_domain_ops_t mpu_backend_ops = {
    .create = mpu_create,
    .destroy = mpu_destroy,
    .activate = mpu_activate,
    .deactivate = mpu_deactivate,
    .map_region = mpu_map_region,
    .unmap_region = mpu_unmap_region,
    .protect_region = mpu_protect_region,
    .query_region = mpu_query_region,
};

// ---------------------------------------------------------------------------
// Prot None / Fallback
// ---------------------------------------------------------------------------
static prot_domain_ops_t prot_none_ops = {
    .create = NULL,
    .destroy = NULL,
    .activate = NULL,
    .map_region = NULL,
    .unmap_region = NULL,
    .protect_region = NULL,
    .query_region = NULL,
};

void prot_domain_init(void) {
    hal_mm_backend_caps_t backend_caps;
    hal_mm_backend_caps(&backend_caps);

    if (backend_caps.kind == HAL_MM_BACKEND_MMU_FULL) {
        active_mode = PROT_MODE_MMU_FULL;
        active_backend = &mmu_full_backend_ops;
    } else if (backend_caps.kind == HAL_MM_BACKEND_MMU_LITE) {
        active_mode = PROT_MODE_MMU_LITE;
        active_backend = &mmu_lite_backend_ops;
    } else if (backend_caps.kind == HAL_MM_BACKEND_MPU_ONLY) {
        hal_mpu_init();
        active_mode = PROT_MODE_MPU_ONLY;
        active_backend = &mpu_backend_ops;
    } else {
        active_mode = PROT_MODE_NONE;
        active_backend = &prot_none_ops;
    }
}

prot_domain_ops_t* prot_domain_get_active_backend(void) {
    return active_backend;
}

int prot_domain_create(prot_domain_t** out_domain) {
    if (!out_domain) return K_ERR_INVALID_ARG;
    if (!active_backend || !active_backend->create) {
        return K_ERR_UNSUPPORTED;
    }
    const int32_t before = mm_pt_page_count();
    int ret = active_backend->create(out_domain);
    if (ret == K_OK && *out_domain) {
        (*out_domain)->account = NULL;
        (*out_domain)->table_pages = (uint32_t)(mm_pt_page_count() - before);
    }
    return ret;
}

kstatus_t prot_domain_set_account(prot_domain_t* domain, mem_account_t* account) {
    if (!domain || domain->account) return K_ERR_BAD_STATE;
    kstatus_t status = mem_account_charge(account, (size_t)domain->table_pages * PAGE_SIZE);
    if (status == K_OK) domain->account = account;
    return status;
}

void prot_domain_destroy(prot_domain_t* domain) {
    if (domain && domain->ops && domain->ops->destroy) {
        mem_account_t *account = domain->account;
        const size_t tables = (size_t)domain->table_pages * PAGE_SIZE;
        domain->ops->destroy(domain);
        mem_account_uncharge(account, tables);
    }
}

/* The most page tables that mapping this size can need: a page of the smallest table maps
 * at least 1 MiB, every level can need one more at each end, and three levels get tables. */
static uint32_t tables_for(const prot_domain_t *domain, size_t size) {
    if (domain->mode != PROT_MODE_MMU_FULL && domain->mode != PROT_MODE_MMU_LITE) return 0U;
    if (size <= PAGE_SIZE) return 3U;
    return 2U * (uint32_t)(size >> 20) + 6U;
}

/* What the call since `before` added to or took from the tables of the domain */
static int32_t tables_settle(prot_domain_t *domain, int32_t before) {
    const int32_t change = mm_pt_page_count() - before;
    domain->table_pages += (uint32_t)change;
    return change;
}

int prot_domain_activate(prot_domain_t* domain) {
    if (!domain) {
        return K_ERR_INVALID_ARG;
    }
    if (!domain->ops || !domain->ops->activate) {
        return K_ERR_UNSUPPORTED;
    }
    return domain->ops->activate(domain);
}

int prot_domain_deactivate(prot_domain_t* domain) {
    if (!domain || !domain->ops) return K_ERR_INVALID_ARG;
    return domain->ops->deactivate ? domain->ops->deactivate(domain) : K_OK;
}

int prot_domain_map_region(prot_domain_t* domain, uintptr_t vaddr, uintptr_t paddr, size_t size, uint32_t flags) {
    if (!domain || !domain->ops || !domain->ops->map_region) return K_ERR_UNSUPPORTED;
    /* Paid in advance, because a new mapping cannot be taken back without a TLB flush */
    const size_t reserved = (size_t)tables_for(domain, size) * PAGE_SIZE;
    kstatus_t status = mem_account_charge(domain->account, reserved);
    if (status != K_OK) return status;
    const int32_t before = mm_pt_page_count();
    int ret = domain->ops->map_region(domain, vaddr, paddr, size, flags);
    const int32_t change = tables_settle(domain, before);
    mem_account_uncharge(domain->account, reserved - (size_t)((intptr_t)change * (intptr_t)PAGE_SIZE));
    return ret;
}

int prot_domain_unmap_region(prot_domain_t* domain, uintptr_t vaddr, size_t size) {
    if (!domain || !domain->ops || !domain->ops->unmap_region) return K_ERR_UNSUPPORTED;
    const int32_t before = mm_pt_page_count();
    int ret = domain->ops->unmap_region(domain, vaddr, size);
    const int32_t change = tables_settle(domain, before);
    mem_account_uncharge(domain->account, (size_t)((intptr_t)-change * (intptr_t)PAGE_SIZE));
    return ret;
}

int prot_domain_protect_region(prot_domain_t* domain, uintptr_t vaddr, size_t size, uint32_t flags) {
    if (!domain || !domain->ops || !domain->ops->protect_region) return K_ERR_UNSUPPORTED;
    return domain->ops->protect_region(domain, vaddr, size, flags);
}

int prot_domain_query_region(prot_domain_t* domain, uintptr_t vaddr, uintptr_t* paddr, uint32_t* flags) {
    if (!domain || !domain->ops || !domain->ops->query_region) return K_ERR_UNSUPPORTED;
    return domain->ops->query_region(domain, vaddr, paddr, flags);
}
