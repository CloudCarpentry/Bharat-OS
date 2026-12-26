#ifndef BHARAT_KERNEL_CAP_LOOKUP_H
#define BHARAT_KERNEL_CAP_LOOKUP_H

#include "trap/syscall_context.h"
#include "capability.h"

/**
 * Syscall-friendly capability lookup wrappers.
 * These helpers use the syscall context to resolve capabilities safely.
 */

static inline kstatus_t bh_syscall_cap_lookup_thread(bh_syscall_ctx_t *ctx,
                                                    uintptr_t cap_id,
                                                    uint64_t required_rights,
                                                    bh_thread_object_t *out) {
    if (!ctx || !ctx->process || !ctx->process->security_sandbox_ctx) {
        return K_ERR_DENIED;
    }
    return cap_lookup_thread((capability_table_t *)ctx->process->security_sandbox_ctx,
                             (uint32_t)cap_id, required_rights, out);
}

static inline kstatus_t bh_syscall_cap_lookup_memory(bh_syscall_ctx_t *ctx,
                                                    uintptr_t cap_id,
                                                    uint64_t required_rights,
                                                    bh_memory_object_t *out) {
    if (!ctx || !ctx->process || !ctx->process->security_sandbox_ctx) {
        return K_ERR_DENIED;
    }
    return cap_lookup_memory((capability_table_t *)ctx->process->security_sandbox_ctx,
                             (uint32_t)cap_id, required_rights, out);
}

static inline kstatus_t bh_syscall_cap_lookup_process(bh_syscall_ctx_t *ctx,
                                                     uintptr_t cap_id,
                                                     uint64_t required_rights,
                                                     bh_process_object_t *out) {
    if (!ctx || !ctx->process || !ctx->process->security_sandbox_ctx) {
        return K_ERR_DENIED;
    }
    return cap_lookup_process((capability_table_t *)ctx->process->security_sandbox_ctx,
                              (uint32_t)cap_id, required_rights, out);
}

static inline kstatus_t bh_syscall_cap_lookup_endpoint(bh_syscall_ctx_t *ctx,
                                                      uintptr_t cap_id,
                                                      uint64_t required_rights,
                                                      bh_endpoint_object_t *out) {
    if (!ctx || !ctx->process || !ctx->process->security_sandbox_ctx) {
        return K_ERR_DENIED;
    }
    capability_table_t *table = (capability_table_t *)ctx->process->security_sandbox_ctx;
    uint32_t cap = (uint32_t)cap_id;
    kstatus_t status = cap_use_here(&table, &cap);
    return status == K_OK ? cap_lookup_endpoint(table, cap, required_rights, out) : status;
}

static inline kstatus_t bh_syscall_cap_lookup_fault_domain(bh_syscall_ctx_t *ctx,
                                                           uintptr_t cap_id,
                                                           uint64_t required_rights,
                                                           void **out_ref) {
    if (!ctx || !ctx->process || !ctx->process->security_sandbox_ctx) {
        return K_ERR_DENIED;
    }
    if (!bh_cap_is_valid_encoding((uint32_t)cap_id)) {
        return K_ERR_CAP_INVALID;
    }
    cap_validation_request_t req = {
        .cap_id = (uint32_t)cap_id,
        .expected_object_type = CAP_TYPE_PROCESS,
        .required_rights = required_rights,
        .requester_pid = ctx->process->process_id,
        .expected_generation = bh_cap_generation((uint32_t)cap_id)
    };
    capability_entry_t entry;
    kstatus_t st = cap_validate_ex((capability_table_t *)ctx->process->security_sandbox_ctx,
                                   &req, &entry);
    if (st == K_OK) {
        if (out_ref) *out_ref = (void *)entry.object_ref;
    }
    return st;
}

static inline kstatus_t bh_syscall_cap_lookup_sched_control(bh_syscall_ctx_t *ctx,
                                                            uintptr_t cap_id,
                                                            uint64_t required_rights,
                                                            void **out_ref) {
    if (!ctx || !ctx->process || !ctx->process->security_sandbox_ctx) {
        return K_ERR_DENIED;
    }
    if (!bh_cap_is_valid_encoding((uint32_t)cap_id)) {
        return K_ERR_CAP_INVALID;
    }
    cap_validation_request_t req = {
        .cap_id = (uint32_t)cap_id,
        .expected_object_type = CAP_TYPE_SCHED,
        .required_rights = required_rights,
        .requester_pid = ctx->process->process_id,
        .expected_generation = bh_cap_generation((uint32_t)cap_id)
    };
    capability_entry_t entry;
    kstatus_t st = cap_validate_ex((capability_table_t *)ctx->process->security_sandbox_ctx,
                                   &req, &entry);
    if (st == K_OK) {
        if (out_ref) *out_ref = (void *)entry.object_ref;
    }
    return st;
}

#endif /* BHARAT_KERNEL_CAP_LOOKUP_H */
