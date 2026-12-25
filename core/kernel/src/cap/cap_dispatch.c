#include "cap_internal.h"

static kstatus_t cap_validate_rights_internal(cap_rights_mask_t entry_rights, cap_rights_mask_t required_rights) {
    if ((entry_rights & required_rights) != required_rights) {
        return K_ERR_CAP_DENIED;
    }
    return K_OK;
}

static kstatus_t cap_validate_object_type_internal(cap_type_t entry_type, cap_type_t expected_type) {
    if (expected_type != CAP_TYPE_NONE && entry_type != expected_type) {
        return K_ERR_CAP_WRONG_TYPE;
    }
    return K_OK;
}

static kstatus_t cap_validate_scope_internal(const capability_table_t *table, uint64_t requester_pid) {
    if (requester_pid == 0) {
        return K_OK;
    }

    if (table->owner_pid != 0 && table->owner_pid != requester_pid) {
        return K_ERR_CAP_DENIED;
    }
    return K_OK;
}

static kstatus_t cap_validate_generation_internal(uint32_t entry_gen, uint64_t expected_gen) {
    if (expected_gen != 0 && (uint32_t)expected_gen != entry_gen) {
        return K_ERR_CAP_STALE;
    }
    return K_OK;
}

kstatus_t cap_validate_ex(capability_table_t *table,
                          const cap_validation_request_t *req,
                          capability_entry_t *out_entry) {
    if (!table || !req) {
        return K_ERR_INVALID_ARG;
    }

    uint32_t id_only = bh_cap_index(req->cap_id);
    uint32_t handle_gen = bh_cap_generation(req->cap_id);

    kstatus_t status = K_ERR_NOT_FOUND;

    spin_lock(&table->lock);

    for (size_t i = 0; i < BHARAT_ARRAY_SIZE(table->entries); ++i) {
        capability_entry_t *e = &table->entries[i];
        if (e->in_use != 0U && e->id == id_only) {
            // 1. Generation check (handle vs entry)
            if (!bh_cap_generation_matches(e->generation, handle_gen)) {
                status = K_ERR_CAP_STALE;
                break;
            }

            // 2. Expected generation check (request vs entry)
            status = cap_validate_generation_internal(e->generation, req->expected_generation);
            if (status != K_OK) break;

            // 3. State check
            if (e->state != CAP_STATE_LIVE) {
                status = K_ERR_CAP_REVOKED;
                break;
            }

            // 4. Object type check
            status = cap_validate_object_type_internal(e->type, req->expected_object_type);
            if (status != K_OK) break;

            // 5. Rights check
            status = cap_validate_rights_internal(e->rights, req->required_rights);
            if (status != K_OK) break;

            // 6. Scope check
            status = cap_validate_scope_internal(table, req->requester_pid);
            if (status != K_OK) break;

            if (out_entry) {
                *out_entry = *e; // Copy by value!
            }
            status = K_OK;
            break;
        }
    }

    spin_unlock(&table->lock);

    if (status != K_OK) {
        extern void console_log(int level, const char* fmt, ...);
        console_log(2,
            "AUDIT [DENY]: caller_pid=%u cap_id=%u expected_type=%u required_rights=0x%llx reason=%d CPU=%u\n",
            req->requester_pid, req->cap_id, req->expected_object_type,
            (unsigned long long)req->required_rights, (int)status, hal_cpu_get_id());
    }

    return status;
}

kstatus_t cap_validate_and_pin(capability_table_t *table,
                               const cap_validation_request_t *req,
                               capability_entry_t *out_entry,
                               uint32_t *out_pinned_slot) {
    if (!table || !req || !out_pinned_slot) {
        return K_ERR_INVALID_ARG;
    }

    uint32_t id_only = bh_cap_index(req->cap_id);
    uint32_t handle_gen = bh_cap_generation(req->cap_id);
    kstatus_t status = K_ERR_NOT_FOUND;

    *out_pinned_slot = UINT32_MAX;

    spin_lock(&table->lock);

    for (size_t i = 0; i < BHARAT_ARRAY_SIZE(table->entries); ++i) {
        capability_entry_t *e = &table->entries[i];
        if (e->in_use != 0U && e->id == id_only) {
            if (!bh_cap_generation_matches(e->generation, handle_gen)) {
                status = K_ERR_CAP_STALE;
                break;
            }
            status = cap_validate_generation_internal(e->generation, req->expected_generation);
            if (status != K_OK) break;
            if (e->state != CAP_STATE_LIVE) {
                status = K_ERR_CAP_REVOKED;
                break;
            }
            status = cap_validate_object_type_internal(e->type, req->expected_object_type);
            if (status != K_OK) break;
            status = cap_validate_rights_internal(e->rights, req->required_rights);
            if (status != K_OK) break;
            status = cap_validate_scope_internal(table, req->requester_pid);
            if (status != K_OK) break;

            e->active_pins++;
            *out_pinned_slot = (uint32_t)i;
            if (out_entry) {
                *out_entry = *e;
            }
            status = K_OK;
            break;
        }
    }

    spin_unlock(&table->lock);
    return status;
}

void cap_unpin(capability_table_t *table, uint32_t pinned_slot) {
    if (!table || pinned_slot >= BHARAT_ARRAY_SIZE(table->entries)) {
        return;
    }
    spin_lock(&table->lock);
    capability_entry_t *e = &table->entries[pinned_slot];
    if (e->in_use != 0U && e->active_pins > 0U) {
        e->active_pins--;
    }
    spin_unlock(&table->lock);
}

kstatus_t cap_lookup_thread(const capability_table_t *table, uint32_t cap_id, cap_rights_mask_t required_rights, bh_thread_object_t *out) {
    if (!table || !out) return K_ERR_INVALID_ARG;
    if (!bh_cap_is_valid_encoding(cap_id)) return K_ERR_CAP_INVALID;

    cap_validation_request_t req = {
        .cap_id = cap_id,
        .expected_object_type = CAP_TYPE_THREAD,
        .required_rights = required_rights,
        .requester_pid = table->owner_pid,
        .expected_generation = bh_cap_generation(cap_id)
    };

    capability_entry_t e;
    kstatus_t st = cap_validate_ex((capability_table_t *)table, &req, &e);
    if (st != K_OK) return st;

    out->tid = (uint64_t)e.object_ref;
    out->thread = (struct bh_thread *)e.object_ref;
    return K_OK;
}

kstatus_t cap_lookup_process(const capability_table_t *table, uint32_t cap_id, cap_rights_mask_t required_rights, bh_process_object_t *out) {
    if (!table || !out) return K_ERR_INVALID_ARG;
    if (!bh_cap_is_valid_encoding(cap_id)) return K_ERR_CAP_INVALID;

    cap_validation_request_t req = {
        .cap_id = cap_id,
        .expected_object_type = CAP_TYPE_PROCESS,
        .required_rights = required_rights,
        .requester_pid = table->owner_pid,
        .expected_generation = bh_cap_generation(cap_id)
    };

    capability_entry_t e;
    kstatus_t st = cap_validate_ex((capability_table_t *)table, &req, &e);
    if (st != K_OK) return st;

    /* Only the CPU that owns the process may use it */
    if (e.owner_core != hal_cpu_get_id()) return K_ERR_CAP_OWNERSHIP;

    out->process = (struct bh_process *)e.object_ref;
    if (out->process) { out->pid = out->process->process_id; } else { out->pid = 0; }
    return K_OK;
}

kstatus_t cap_lookup_memory(const capability_table_t *table, uint32_t cap_id, cap_rights_mask_t required_rights, bh_memory_object_t *out) {
    if (!table || !out) return K_ERR_INVALID_ARG;
    if (!bh_cap_is_valid_encoding(cap_id)) return K_ERR_CAP_INVALID;

    cap_validation_request_t req = {
        .cap_id = cap_id,
        .expected_object_type = CAP_TYPE_MEMORY,
        .required_rights = required_rights,
        .requester_pid = table->owner_pid,
        .expected_generation = bh_cap_generation(cap_id)
    };

    capability_entry_t e;
    kstatus_t st = cap_validate_ex((capability_table_t *)table, &req, &e);
    if (st != K_OK) return st;

    out->base = (phys_addr_t)e.object_ref;
    out->size = 4096;
    out->flags = e.flags;
    return K_OK;
}

kstatus_t cap_lookup_endpoint(const capability_table_t *table, uint32_t cap_id, cap_rights_mask_t required_rights, bh_endpoint_object_t *out) {
    if (!table || !out) return K_ERR_INVALID_ARG;
    if (!bh_cap_is_valid_encoding(cap_id)) return K_ERR_CAP_INVALID;

    cap_validation_request_t req = {
        .cap_id = cap_id,
        .expected_object_type = CAP_TYPE_ENDPOINT,
        .required_rights = required_rights,
        .requester_pid = table->owner_pid,
        .expected_generation = bh_cap_generation(cap_id)
    };

    capability_entry_t e;
    kstatus_t st = cap_validate_ex((capability_table_t *)table, &req, &e);
    if (st != K_OK) return st;

    out->endpoint_id = (uintptr_t)e.id;
    out->endpoint_ref = (void *)e.object_ref;
    return K_OK;
}

static cap_type_t map_bharat_type_to_kernel(bharat_cap_object_type_t type) {
    switch (type) {
        case BHARAT_CAP_OBJ_NONE:        return CAP_TYPE_NONE;
        case BHARAT_CAP_OBJ_SERVICE:     return CAP_TYPE_NONE;
        case BHARAT_CAP_OBJ_NET_IFACE:   return CAP_TYPE_NETDEV;
        case BHARAT_CAP_OBJ_ROUTE_TABLE: return CAP_TYPE_NONE;
        case BHARAT_CAP_OBJ_ENDPOINT:    return CAP_TYPE_ENDPOINT;
        case BHARAT_CAP_OBJ_PROCESS:     return CAP_TYPE_PROCESS;
        case BHARAT_CAP_OBJ_VM_SPACE:    return CAP_TYPE_VM_SPACE;
        case BHARAT_CAP_OBJ_DEVICE:      return CAP_TYPE_ACCEL_DEVICE;
        case BHARAT_CAP_OBJ_DMA_DOMAIN:  return CAP_TYPE_DMA_DOMAIN;
        default:                         return CAP_TYPE_NONE;
    }
}

static cap_rights_mask_t map_bharat_rights_to_kernel(cap_type_t type, uint64_t rights) {
    cap_rights_mask_t r = 0;
    if (type == CAP_TYPE_VM_SPACE) {
        if (rights & BHARAT_CAP_RIGHT_READ)    r |= CAP_RIGHT_QUERY;
        if (rights & BHARAT_CAP_RIGHT_WRITE)   r |= CAP_RIGHT_VMM_MANAGE;
        if (rights & BHARAT_CAP_RIGHT_EXECUTE) r |= CAP_RIGHT_MEMORY_MAP;
        if (rights & BHARAT_CAP_RIGHT_GRANT)   r |= CAP_RIGHT_DELEGATE;
    } else if (type == CAP_TYPE_MEMORY || type == CAP_TYPE_NET_BUFFER) {
        if (rights & BHARAT_CAP_RIGHT_READ)    r |= CAP_RIGHT_MEMORY_MAP;
        if (rights & BHARAT_CAP_RIGHT_WRITE)   r |= CAP_RIGHT_MEMORY_UNMAP;
        if (rights & BHARAT_CAP_RIGHT_EXECUTE) r |= CAP_RIGHT_MEMORY_SHARE;
        if (rights & BHARAT_CAP_RIGHT_GRANT)   r |= CAP_RIGHT_DELEGATE;
    } else if (type == CAP_TYPE_ENDPOINT || type == CAP_TYPE_CRYPTO_ENDPOINT) {
        if (rights & BHARAT_CAP_RIGHT_READ)    r |= CAP_RIGHT_ENDPOINT_RECEIVE;
        if (rights & BHARAT_CAP_RIGHT_WRITE)   r |= CAP_RIGHT_ENDPOINT_SEND;
        if (rights & BHARAT_CAP_RIGHT_GRANT)   r |= CAP_RIGHT_DELEGATE;
    } else if (type == CAP_TYPE_PROCESS) {
        if (rights & BHARAT_CAP_RIGHT_READ)    r |= CAP_RIGHT_PROCESS_MANAGE;
        if (rights & BHARAT_CAP_RIGHT_WRITE)   r |= CAP_RIGHT_PROCESS_MANAGE;
        if (rights & BHARAT_CAP_RIGHT_EXECUTE) r |= CAP_RIGHT_RESOURCE_ALLOC;
        if (rights & BHARAT_CAP_RIGHT_GRANT)   r |= CAP_RIGHT_DELEGATE;
    } else if (type == CAP_TYPE_THREAD || type == CAP_TYPE_SCHED) {
        if (rights & BHARAT_CAP_RIGHT_EXECUTE) r |= CAP_RIGHT_SCHEDULE;
        if (rights & BHARAT_CAP_RIGHT_GRANT)   r |= CAP_RIGHT_DELEGATE;
    } else {
        if (rights & BHARAT_CAP_RIGHT_READ)    r |= CAP_RIGHT_READ;
        if (rights & BHARAT_CAP_RIGHT_WRITE)   r |= CAP_RIGHT_WRITE;
        if (rights & BHARAT_CAP_RIGHT_EXECUTE) r |= CAP_RIGHT_EXECUTE;
        if (rights & BHARAT_CAP_RIGHT_GRANT)   r |= CAP_RIGHT_DELEGATE;
    }
    return r;
}

bharat_cap_status_t kernel_cap_authority_resolver(
    bharat_cap_handle_t handle,
    bharat_cap_object_type_t expected_object_type,
    uint64_t expected_object_id,
    uint64_t required_rights,
    const bharat_cap_scope_t *required_scope,
    bharat_cap_validation_result_t *out_result)
{
    uint32_t cpu = hal_cpu_get_id();
    capability_table_t* table = NULL;
    if (g_cpu_locals[cpu].current && g_cpu_locals[cpu].current->process) {
        table = g_cpu_locals[cpu].current->process->security_sandbox_ctx;
    }

    if (!table) {
        if (out_result) {
            out_result->allowed = false;
            out_result->status = BHARAT_CAP_NOT_FOUND;
        }
        return BHARAT_CAP_NOT_FOUND;
    }

    cap_validation_request_t req = {0};
    req.cap_id = (uint32_t)handle;
    req.expected_object_type = map_bharat_type_to_kernel(expected_object_type);
    req.required_rights = map_bharat_rights_to_kernel(req.expected_object_type, required_rights);
    req.requester_pid = table->owner_pid;
    req.expected_generation = bh_cap_generation((uint32_t)handle);

    capability_entry_t entry;
    kstatus_t status = cap_validate_ex(table, &req, &entry);

    if (status == K_OK) {
        // Enforce object identity matching if caller specified a concrete object ID
        if (expected_object_id != 0U && entry.object_ref != expected_object_id) {
            if (out_result) {
                out_result->allowed = false;
                out_result->status = BHARAT_CAP_OBJECT_MISMATCH;
            }
            return BHARAT_CAP_OBJECT_MISMATCH;
        }

        // Enforce scope constraints if caller specified a scope requirement
        if (required_scope != NULL && required_scope->kind != BHARAT_CAP_SCOPE_GLOBAL) {
            if (required_scope->scope_id != 0U &&
                entry.scope_id != (uint32_t)required_scope->scope_id &&
                entry.object_ref != required_scope->scope_id) {
                if (out_result) {
                    out_result->allowed = false;
                    out_result->status = BHARAT_CAP_SCOPE_DENIED;
                }
                return BHARAT_CAP_SCOPE_DENIED;
            }
        }

        if (out_result) {
            out_result->allowed = true;
            out_result->status = BHARAT_CAP_OK;
            out_result->descriptor.handle = handle;
            out_result->descriptor.cap_id = entry.id;
            out_result->descriptor.object_type = expected_object_type;
            out_result->descriptor.object_id = entry.object_ref;
            out_result->descriptor.rights = required_rights;
            out_result->descriptor.generation = entry.generation;
            out_result->descriptor.state = entry.state;
            if (required_scope != NULL) {
                out_result->descriptor.scope = *required_scope;
            } else {
                out_result->descriptor.scope.kind = BHARAT_CAP_SCOPE_GLOBAL;
                out_result->descriptor.scope.scope_id = entry.scope_id;
            }
        }
        return BHARAT_CAP_OK;
    } else {
        bharat_cap_status_t out_status = BHARAT_CAP_NOT_FOUND;
        switch (status) {
            case K_ERR_CAP_STALE:      out_status = BHARAT_CAP_STALE; break;
            case K_ERR_CAP_REVOKED:    out_status = BHARAT_CAP_REVOKED; break;
            case K_ERR_CAP_DENIED:     out_status = BHARAT_CAP_RIGHTS_DENIED; break;
            case K_ERR_CAP_WRONG_TYPE: out_status = BHARAT_CAP_OBJECT_MISMATCH; break;
            default:                   out_status = BHARAT_CAP_NOT_FOUND; break;
        }
        if (out_result) {
            out_result->allowed = false;
            out_result->status = out_status;
        }
        return out_status;
    }
}

void __attribute__((weak)) bharat_cap_register_authority_resolver(bharat_cap_authority_resolver_fn_t resolver) {
    (void)resolver;
}
