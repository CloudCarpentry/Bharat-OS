#include "cap_internal.h"
#include "capability/cap_access.h"

void __attribute__((weak)) bh_memory_object_acquire(uint64_t physical_base) {
    (void)physical_base;
}

void __attribute__((weak)) bh_memory_object_release(uint64_t physical_base) {
    (void)physical_base;
}

int __attribute__((weak)) ipc_endpoint_acquire_send_cap(uint64_t endpoint_obj_ref) {
    (void)endpoint_obj_ref;
    return 0;
}

int __attribute__((weak)) ipc_endpoint_acquire_recv_cap(uint64_t endpoint_obj_ref) {
    (void)endpoint_obj_ref;
    return 0;
}

int __attribute__((weak)) ipc_endpoint_release_send_cap(uint64_t endpoint_obj_ref) {
    (void)endpoint_obj_ref;
    return 0;
}

int __attribute__((weak)) ipc_endpoint_release_recv_cap(uint64_t endpoint_obj_ref) {
    (void)endpoint_obj_ref;
    return 0;
}

bh_cap_cspace_registry_entry_t
    g_cap_cspace_registry[MAX_CPUS][BH_CAP_CSPACES_PER_CORE];
capability_table_t g_cap_bootstrap_cspaces[MAX_CPUS];
bool g_cap_bootstrap_cspaces_used[MAX_CPUS];

/* Owner-local registry lifetime serialization. Lock order is registry -> CSpace
 * locks in cap_lock_two_tables order. Never enter remote delegation while held.
 * IRQ masking prevents an owner-core teardown from preempting a local install. */
static spinlock_t g_cap_registry_lifetime_lock[MAX_CPUS];

_Static_assert(MAX_CPUS <= (UINT32_C(1) << BH_CAP_CSPACE_OWNER_BITS),
               "CSpace identity must encode every owner core");
_Static_assert(BH_CAP_CSPACES_PER_CORE <=
                   (UINT32_C(1) << BH_CAP_CSPACE_SLOT_BITS),
               "CSpace identity must encode every registry slot");
capability_entry_t* cap_find_entry(capability_table_t* table, uint32_t cap_id) {
    if (!BHARAT_PTR_NON_NULL(table) || cap_id == 0U) {
        return NULL;
    }

    for (size_t i = 0; i < BHARAT_ARRAY_SIZE(table->entries); ++i) {
        capability_entry_t* e = &table->entries[i];
        if (e->in_use != 0U && e->id == cap_id) {
            return e;
        }
    }
    return NULL;
}

capability_table_t* cap_table_create(void) {
    uint32_t owner_core = hal_cpu_get_id();
    if (owner_core >= MAX_CPUS) {
        return NULL;
    }

    uint32_t slot = BH_CAP_CSPACES_PER_CORE;
    uint32_t generation = 0U;
    hal_irq_state_t irq_state;
    spin_lock_irqsave(&g_cap_registry_lifetime_lock[owner_core], &irq_state);
    for (uint32_t i = 0U; i < BH_CAP_CSPACES_PER_CORE; ++i) {
        bh_cap_cspace_registry_entry_t *entry =
            &g_cap_cspace_registry[owner_core][i];
        if (entry->table == NULL && !entry->reserved &&
            entry->generation < BH_CAP_CSPACE_GENERATION_MAX) {
            entry->reserved = true;
            generation = ++entry->generation;
            slot = i;
            break;
        }
    }
    spin_unlock_irqrestore(&g_cap_registry_lifetime_lock[owner_core], irq_state);
    if (slot == BH_CAP_CSPACES_PER_CORE) {
        return NULL;
    }

    capability_table_t *table = kmalloc(sizeof(*table));
    bool bootstrap_storage = false;
    if (table == NULL) {
        spin_lock_irqsave(&g_cap_registry_lifetime_lock[owner_core], &irq_state);
        if (!g_cap_bootstrap_cspaces_used[owner_core]) {
            g_cap_bootstrap_cspaces_used[owner_core] = true;
            bootstrap_storage = true;
            table = &g_cap_bootstrap_cspaces[owner_core];
        }
        spin_unlock_irqrestore(&g_cap_registry_lifetime_lock[owner_core], irq_state);
        if (table == NULL) {
            spin_lock_irqsave(&g_cap_registry_lifetime_lock[owner_core], &irq_state);
            g_cap_cspace_registry[owner_core][slot].reserved = false;
            spin_unlock_irqrestore(&g_cap_registry_lifetime_lock[owner_core], irq_state);
            return NULL;
        }
    }

    memset(table, 0, sizeof(*table));
    spin_lock_init(&table->lock);
    bh_id_allocator_init(&table->id_allocator, table->id_bitmap,
                          BHARAT_ARRAY_SIZE(table->entries));
    table->cspace_id = cap_cspace_id_make(owner_core, slot, generation);
    table->owner_core = (uint16_t)owner_core;
    table->registry_slot = (uint16_t)slot;
    for (size_t i = 0U; i < BHARAT_ARRAY_SIZE(table->entries); ++i) {
        table->entries[i].parent = cap_locator_null();
        table->entries[i].first_child = cap_locator_null();
        table->entries[i].next_sibling = cap_locator_null();
    }

    spin_lock_irqsave(&g_cap_registry_lifetime_lock[owner_core], &irq_state);
    bh_cap_cspace_registry_entry_t *entry =
        &g_cap_cspace_registry[owner_core][slot];
    entry->uses_bootstrap_storage = bootstrap_storage;
    entry->table = table;
    entry->reserved = false;
    spin_unlock_irqrestore(&g_cap_registry_lifetime_lock[owner_core], irq_state);
    bharat_cap_register_authority_resolver(kernel_cap_authority_resolver);
    return table;
}

int cap_table_init_for_process(bh_process_t* proc) {
    if (!BHARAT_PTR_NON_NULL(proc)) {
        return -1;
    }

    capability_table_t* t = cap_table_create();
    if (!t) {
        return -2;
    }

    t->owner_pid = proc->process_id;
    proc->security_sandbox_ctx = t;
    return 0;
}

static bh_cap_locator_t cap_first_child(const bh_cap_locator_t *node) {
    capability_table_t *table = cap_locator_resolve_table(node);
    bh_cap_locator_t child = cap_locator_null();
    if (table != NULL) {
        spin_lock(&table->lock);
        child = table->entries[node->slot].first_child;
        spin_unlock(&table->lock);
    }
    return child;
}

/* An entry that goes away while its children stay hands them to its own parent, so
 * that revoking an ancestor still finds them. */
static void cap_entry_release_children(const bh_cap_locator_t *node,
                                       const bh_cap_locator_t *parent) {
    capability_table_t *parent_table =
        parent->owner_core == node->owner_core ? cap_locator_resolve_table(parent) : NULL;
    if (parent_table != NULL &&
        parent_table->entries[parent->slot].generation != parent->generation) {
        parent_table = NULL;
    }

    bh_cap_locator_t child = cap_first_child(node);
    while (!cap_locator_is_null(&child)) {
        cap_tree_unlink(&child);
        capability_table_t *child_table = cap_locator_resolve_table(&child);
        if (child_table == NULL) {
            return;
        }
        bh_cap_locator_t next = cap_locator_null();
        if (parent_table != NULL) {
            spin_lock(&parent_table->lock);
            next = parent_table->entries[parent->slot].first_child;
            parent_table->entries[parent->slot].first_child = child;
            spin_unlock(&parent_table->lock);
        }
        spin_lock(&child_table->lock);
        child_table->entries[child.slot].parent = *parent;
        child_table->entries[child.slot].next_sibling = next;
        cap_arrival_add(child_table, child.slot);
        spin_unlock(&child_table->lock);
        child = cap_first_child(node);
    }
}

kstatus_t cap_table_destroy(capability_table_t* table) {
    if (!table) return K_ERR_INVALID_ARG;
    uint32_t owner_core = table->owner_core;
    uint32_t slot = table->registry_slot;
    if (owner_core >= MAX_CPUS || slot >= BH_CAP_CSPACES_PER_CORE) {
        return K_ERR_INVALID_ARG;
    }
    if (owner_core != hal_cpu_get_id()) {
        return K_ERR_CAP_OWNERSHIP; /* CSpace teardown is an owner-core operation. */
    }
    if (g_cap_cspace_registry[owner_core][slot].table != table) {
        return K_ERR_CAP_STALE;
    }
    for (uint32_t i = 0U; i < BHARAT_ARRAY_SIZE(table->entries); ++i) {
        capability_entry_t *e = &table->entries[i];
        /* A child on another CPU could not be found any more once its parent is gone */
        if (e->in_use != 0U && e->remote_child_cores != 0U &&
            cap_table_revoke(table, e->id | (e->generation << BH_CAP_GEN_SHIFT)) != 0) {
            return K_ERR_TIMEOUT; /* Stay registered, so that revoking an ancestor still works */
        }
        bh_cap_locator_t node = cap_locator_make(table, i, e->generation, 0U);
        if (e->in_use != 0U && cap_access_end_capability(&node) != K_OK) {
            return K_ERR_TIMEOUT; /* Its mappings are still in use, so they must stay findable */
        }
    }
    for (uint32_t i = 0U; i < BHARAT_ARRAY_SIZE(table->entries); ++i) {
        const capability_entry_t *e = &table->entries[i];
        if (e->in_use != 0U) {
            bh_cap_locator_t node = cap_locator_make(table, i, e->generation, 0U);
            bh_cap_locator_t parent = e->parent;
            cap_entry_release_children(&node, &parent);
            cap_tree_unlink(&node);
            cap_arrival_remove(table, i);
        }
    }
    hal_irq_state_t irq_state;
    spin_lock_irqsave(&g_cap_registry_lifetime_lock[owner_core], &irq_state);
    bh_cap_cspace_registry_entry_t *registered =
        &g_cap_cspace_registry[owner_core][slot];
    if (registered->table != table) {
        spin_unlock_irqrestore(&g_cap_registry_lifetime_lock[owner_core], irq_state);
        return K_ERR_CAP_STALE;
    }
    registered->table = NULL;
    bool bootstrap_storage = registered->uses_bootstrap_storage;
    if (bootstrap_storage) {
        g_cap_bootstrap_cspaces_used[owner_core] = false;
        registered->uses_bootstrap_storage = false;
    }
    spin_unlock_irqrestore(&g_cap_registry_lifetime_lock[owner_core], irq_state);

    for (size_t i = 0U; i < BHARAT_ARRAY_SIZE(table->entries); ++i) {
        capability_entry_t *e = &table->entries[i];
        if (e->in_use != 0U && e->state == CAP_STATE_LIVE) {
            cap_object_ref_release(e->type, e->object_ref, e->rights);
            e->state = CAP_STATE_FREE;
            e->in_use = 0U;
        }
    }

    if (!bootstrap_storage) {
        kfree(table);
    }
    return K_OK;
}

int cap_table_grant(capability_table_t* table,
                    cap_type_t type,
                    uint64_t object_ref,
                    uint64_t rights,
                    uint32_t* out_cap_id) {
    return cap_table_grant_scoped(table, type, object_ref, 0U, rights, out_cap_id);
}

int cap_table_grant_scoped(capability_table_t *table, cap_type_t type, uint64_t object_ref,
                           uint32_t scope_id, cap_rights_mask_t rights,
                           uint32_t *out_cap_id) {
    if (!BHARAT_PTR_NON_NULL(table) || type == CAP_TYPE_NONE) {
        return -1;
    }

    if (!cap_rights_valid(type, rights) || rights == CAP_RIGHT_NONE) {
        return -3;
    }

    uint32_t found_id = 0;
    int ret = -2;

    spin_lock(&table->lock);

    uint32_t slot_idx;
    if (bh_id_allocator_alloc(&table->id_allocator, &slot_idx) == K_OK) {
            capability_entry_t* e = &table->entries[slot_idx];
            e->id = slot_idx + 1;
            e->state = CAP_STATE_LIVE;
            e->type = type;
            e->rights = rights;
            e->object_ref = object_ref;
            e->flags = 0U;
            e->active_pins = 0U;
            e->scope_id = scope_id;
            e->parent = cap_locator_null();
            e->first_child = cap_locator_null();
            e->next_sibling = cap_locator_null();
            e->generation++;

            e->owner_core = hal_cpu_get_id();

            e->instance_id.origin_core = hal_cpu_get_id();
            e->instance_id.object_id = e->object_ref;
            e->instance_id.slot_gen = e->generation;
            e->instance_id.rights_digest = e->rights;
            e->revocation_epoch = 0;
            e->remote_child_cores = 0U;
            e->remote_depth = 0U;

            e->in_use = 1U;
            found_id = e->id | (e->generation << 16);
            ret = 0;
    }

    spin_unlock(&table->lock);

    if (ret == 0) {
        cap_object_ref_acquire(type, object_ref, rights);
        if (out_cap_id) {
            *out_cap_id = found_id;
        }
    }

    return ret;
}

int cap_table_lookup(const capability_table_t* table,
                     uint32_t cap_id,
                     cap_type_t required_type,
                     uint64_t required_rights,
                     capability_entry_t* out_entry) {
    if (!BHARAT_PTR_NON_NULL(table) || cap_id == 0U) {
        return -1;
    }

    uint32_t id_only = cap_id & 0xFFFF;
    uint32_t generation = cap_id >> 16;

    capability_entry_t found_entry = {0};
    int ret = -4;

    capability_table_t* t = (capability_table_t*)table;
    spin_lock(&t->lock);

    for (size_t i = 0; i < BHARAT_ARRAY_SIZE(table->entries); ++i) {
        const capability_entry_t* e = &table->entries[i];
        if (e->in_use != 0U && e->id == id_only) {
            if (!bh_cap_generation_matches(e->generation, generation)) {
                ret = -6;
                break;
            }
            if (e->state != CAP_STATE_LIVE) {
                ret = -7;
                break;
            }
            if (required_type != CAP_TYPE_NONE && e->type != required_type) {
                ret = -2;
                break;
            }
            if ((e->rights & required_rights) != required_rights) {
                ret = -3;
                break;
            }
            found_entry = *e;
            ret = 0;
            break;
        }
    }

    spin_unlock(&t->lock);

    if (ret == 0 && out_entry) {
        *out_entry = found_entry;
    }

    return ret;
}

static int cap_table_delegate_local(capability_table_t* src,
                                    capability_table_t* dst,
                                    uint32_t cap_id,
                                    uint64_t delegated_rights,
                                    uint32_t* out_new_cap_id,
                                    const bh_cap_locator_t *expected) {
    cap_lock_two_tables(src, dst);

    int ret = -2;
    uint32_t src_slot_idx = UINT32_MAX;
    capability_entry_t* src_entry = NULL;

    uint32_t id_only = cap_id & 0xFFFF;
    uint32_t generation = cap_id >> 16;

    for (size_t i = 0; i < BHARAT_ARRAY_SIZE(src->entries); ++i) {
        if (src->entries[i].in_use != 0U && src->entries[i].id == id_only) {
            if (!bh_cap_generation_matches(src->entries[i].generation, generation)) {
                break;
            }
            if (src->entries[i].state != CAP_STATE_LIVE) {
                break;
            }
            src_entry = &src->entries[i];
            src_slot_idx = (uint32_t)i;
            break;
        }
    }

    if (!src_entry || (expected != NULL &&
        (src_slot_idx != expected->slot ||
         src_entry->generation != expected->generation ||
         src_entry->revocation_epoch != expected->revocation_epoch))) {
        ret = -51;
    } else if ((src_entry->rights & CAP_RIGHT_DELEGATE) == 0U) {
        ret = -52;
    } else if ((src_entry->rights & delegated_rights) != delegated_rights) {
        ret = -53;
    } else if (!cap_rights_valid(src_entry->type, delegated_rights)) {
        ret = -54;
    } else if (delegated_rights == CAP_RIGHT_NONE) {
        ret = -55;
    } else {
        uint32_t found_id = 0;
        ret = -2;

        uint32_t dst_slot_idx;
        if (bh_id_allocator_alloc(&dst->id_allocator, &dst_slot_idx) == K_OK) {
                capability_entry_t* dst_entry = &dst->entries[dst_slot_idx];
                dst_entry->id = dst_slot_idx + 1;
                dst_entry->state = CAP_STATE_LIVE;
                dst_entry->type = src_entry->type;
                dst_entry->rights = delegated_rights;
                dst_entry->object_ref = src_entry->object_ref;
                dst_entry->flags = src_entry->flags;
                dst_entry->active_pins = 0U;
                dst_entry->scope_id = src_entry->scope_id;

                dst_entry->parent = cap_locator_make(src, src_slot_idx,
                                                     src_entry->generation,
                                                     (uint32_t)src_entry->revocation_epoch);

                dst_entry->first_child = cap_locator_null();
                dst_entry->next_sibling = src_entry->first_child;

                dst_entry->generation++;
                dst_entry->owner_core = src_entry->owner_core;

                dst_entry->instance_id = src_entry->instance_id;
                dst_entry->instance_id.rights_digest = delegated_rights;
                dst_entry->instance_id.slot_gen = dst_entry->generation;
                dst_entry->revocation_epoch = src_entry->revocation_epoch;
                dst_entry->remote_child_cores = 0U;
                dst_entry->remote_depth = src_entry->remote_depth;

                dst_entry->in_use = 1U;

                src_entry->first_child = cap_locator_make(dst, dst_slot_idx,
                                                          dst_entry->generation,
                                                          (uint32_t)dst_entry->revocation_epoch);

                found_id = dst_entry->id | (dst_entry->generation << 16);
                ret = 0;
        }

        if (ret == 0 && out_new_cap_id) {
            *out_new_cap_id = found_id;
        }
    }

    cap_type_t acquired_type = (ret == 0 && src_entry != NULL) ? src_entry->type : CAP_TYPE_NONE;
    uint64_t acquired_obj_ref = (ret == 0 && src_entry != NULL) ? src_entry->object_ref : 0U;

    cap_unlock_two_tables(src, dst);

    if (ret == 0) {
        cap_object_ref_acquire(acquired_type, acquired_obj_ref, delegated_rights);
    }

    return ret;
}

kstatus_t cap_share_with_core(capability_table_t *src, uint32_t cap_id, cap_rights_mask_t rights,
                              uint32_t core, capability_entry_t *out_source,
                              bh_cap_locator_t *out_parent) {
    uint32_t slot = bh_cap_index(cap_id) - 1U;
    if (slot >= BHARAT_ARRAY_SIZE(src->entries)) {
        return K_ERR_CAP_INVALID;
    }

    spin_lock(&src->lock);
    capability_entry_t *entry = &src->entries[slot];
    if (entry->in_use == 0U || entry->state != CAP_STATE_LIVE ||
        !bh_cap_generation_matches(entry->generation, bh_cap_generation(cap_id)) ||
        (entry->rights & CAP_RIGHT_DELEGATE) == 0U ||
        (entry->rights & rights) != rights || rights == CAP_RIGHT_NONE ||
        !cap_rights_valid(entry->type, rights) || !cap_type_can_cross_cores(entry->type) ||
        entry->remote_depth >= BH_CAP_MAX_REMOTE_DEPTH) {
        spin_unlock(&src->lock);
        return K_ERR_CAP_DENIED;
    }
    /* Recorded before the entry leaves, so a revoke that starts now also asks that
     * CPU. Its question is queued behind the entry. */
    entry->remote_child_cores |= 1U << core;
    *out_source = *entry;
    *out_parent = cap_locator_make(src, slot, entry->generation,
                                   (uint32_t)entry->revocation_epoch);
    spin_unlock(&src->lock);
    return K_OK;
}

static int cap_table_delegate_remote(capability_table_t* src,
                                     capability_table_t* dst,
                                     uint32_t cap_id,
                                     uint64_t delegated_rights,
                                     uint32_t* out_new_cap_id) {
    if (!cap_remote_cpu_ready(dst->owner_core)) {
        return -6;
    }

    capability_entry_t source;
    bh_cap_locator_t parent;
    kstatus_t status = cap_share_with_core(src, cap_id, delegated_rights, dst->owner_core,
                                           &source, &parent);
    if (status != K_OK) {
        return status;
    }

    uint32_t new_cap_id = 0U;
    status = cap_remote_install(&source, &parent, dst, delegated_rights, &new_cap_id);
    if (status != K_OK) {
        return status;
    }

    /* The source may have been revoked during the wait; that revoke also takes the child. */
    spin_lock(&src->lock);
    const capability_entry_t *entry = &src->entries[parent.slot];
    bool still_live = entry->in_use != 0U && entry->state == CAP_STATE_LIVE &&
                      entry->generation == parent.generation;
    spin_unlock(&src->lock);
    if (!still_live) {
        return K_ERR_CAP_REVOKED;
    }
    if (out_new_cap_id) {
        *out_new_cap_id = new_cap_id;
    }
    return 0;
}

int cap_table_delegate(capability_table_t* src,
                       capability_table_t* dst,
                       uint32_t cap_id,
                       uint64_t delegated_rights,
                       uint32_t* out_new_cap_id) {
    if (!BHARAT_PTR_NON_NULL(src) || !BHARAT_PTR_NON_NULL(dst) || cap_id == 0U) {
        return -1;
    }

    uint32_t current_core = hal_cpu_get_id();
    uint32_t target_core = dst->owner_core;
    bool destination_is_registered =
        target_core < MAX_CPUS &&
        dst->registry_slot < BH_CAP_CSPACES_PER_CORE &&
        g_cap_cspace_registry[target_core][dst->registry_slot].table == dst &&
        dst->cspace_id != 0U;
    if (!destination_is_registered) {
        return -6;
    }
    if (src->owner_core != current_core) {
        return K_ERR_CAP_OWNERSHIP;
    }
    if (target_core == current_core) {
        return cap_table_delegate_local(src, dst, cap_id, delegated_rights, out_new_cap_id, NULL);
    }
    return cap_table_delegate_remote(src, dst, cap_id, delegated_rights, out_new_cap_id);
}

kstatus_t bh_cap_transfer_capture(capability_table_t *table, uint32_t cap_id,
                                   cap_rights_mask_t rights,
                                   bh_cap_locator_t *out_locator) {
    if (table == NULL || out_locator == NULL || rights == CAP_RIGHT_NONE) {
        return K_ERR_INVALID_ARG;
    }
    *out_locator = cap_locator_null();
    uint32_t core = hal_cpu_get_id();
    if (core >= MAX_CPUS || table->owner_core != core ||
        table->registry_slot >= BH_CAP_CSPACES_PER_CORE) {
        return K_ERR_CAP_OWNERSHIP;
    }
    hal_irq_state_t irq_state;
    spin_lock_irqsave(&g_cap_registry_lifetime_lock[core], &irq_state);
    kstatus_t result = K_ERR_CAP_STALE;
    if (g_cap_cspace_registry[core][table->registry_slot].table == table &&
        table->cspace_id != 0U) {
        spin_lock(&table->lock);
        for (uint32_t i = 0; i < BHARAT_ARRAY_SIZE(table->entries); ++i) {
            capability_entry_t *entry = &table->entries[i];
            if (entry->in_use != 0U && entry->id == bh_cap_index(cap_id) &&
                bh_cap_generation_matches(entry->generation, bh_cap_generation(cap_id)) &&
                entry->state == CAP_STATE_LIVE &&
                (entry->rights & CAP_RIGHT_DELEGATE) != 0U &&
                cap_can_transfer(entry->type, entry->rights, rights)) {
                *out_locator = cap_locator_make(table, i, entry->generation,
                                                (uint32_t)entry->revocation_epoch);
                result = K_OK;
                break;
            }
        }
        spin_unlock(&table->lock);
    }
    spin_unlock_irqrestore(&g_cap_registry_lifetime_lock[core], irq_state);
    return result;
}

kstatus_t bh_cap_transfer_install(const bh_cap_locator_t *locator,
                                   capability_table_t *destination,
                                   cap_rights_mask_t rights,
                                   uint32_t *out_cap_id) {
    if (locator == NULL || destination == NULL || out_cap_id == NULL ||
        rights == CAP_RIGHT_NONE) {
        return K_ERR_INVALID_ARG;
    }
    *out_cap_id = 0U;
    uint32_t core = hal_cpu_get_id();
    if (core >= MAX_CPUS || destination->owner_core != core) {
        return K_ERR_CAP_OWNERSHIP;
    }
    if (locator->owner_core != core) {
        return cap_remote_fetch(locator, destination, rights, out_cap_id);
    }
    hal_irq_state_t irq_state;
    spin_lock_irqsave(&g_cap_registry_lifetime_lock[core], &irq_state);
    capability_table_t *source = cap_locator_resolve_table(locator);
    kstatus_t result = K_ERR_CAP_STALE;
    if (source != NULL && locator->slot < BHARAT_ARRAY_SIZE(source->entries) &&
        destination->registry_slot < BH_CAP_CSPACES_PER_CORE &&
        g_cap_cspace_registry[core][destination->registry_slot].table == destination) {
        uint32_t cap_id = (uint32_t)(locator->slot + 1U) |
                          (locator->generation << BH_CAP_GEN_SHIFT);
        int delegated = cap_table_delegate_local(source, destination, cap_id,
                                                 rights, out_cap_id, locator);
        result = delegated == 0 ? K_OK :
                 delegated == -2 ? K_ERR_NO_RESOURCES : K_ERR_CAP_STALE;
    }
    spin_unlock_irqrestore(&g_cap_registry_lifetime_lock[core], irq_state);
    return result;
}
