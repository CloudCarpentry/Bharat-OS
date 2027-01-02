#include "trap/syscall_context.h"
#include "syscall/usercopy.h"
#include "trap/syscall_status.h"
#include "kernel/status.h"
#include "sched/sched.h"
#include "capability.h"
#include "capability/cap_access.h"
#include "capability/cap_lookup.h"
#include "syscall/syscall_capability.h"
#include "ipc_endpoint.h"
#include "boot/boot_session.h"
#include "mm.h"
#include "mm/vm_memory_cap.h"
#include "hal/hal.h"
#include "bharat/cpu_local.h"
#include <bharat/uapi/syscall_args.h>
#include <bharat/uapi/time/time.h>
#include "time/ktime.h"

#define TRAP_SUCCESS 0L

bh_operation_result_t bh_sys_nop(bh_syscall_ctx_t *ctx) {
    return bh_op_result_kstatus(K_OK);
}

bh_operation_result_t bh_sys_time_get(bh_syscall_ctx_t *ctx) {
    uint64_t now_ns;
    bh_status_t st;

    if ((uint32_t)ctx->regs.arg[0] != BH_CLOCK_MONOTONIC) {
        return bh_op_result_kstatus(K_ERR_UNSUPPORTED);
    }
    now_ns = bh_ktime_now();
    /* The counters of two CPUs may differ, and the thread may have moved since. */
    if (now_ns < ctx->thread->last_clock_ns) now_ns = ctx->thread->last_clock_ns;
    ctx->thread->last_clock_ns = now_ns;
    st = bh_copy_to_user((void *)ctx->regs.arg[1], &now_ns, sizeof(now_ns));
    return bh_op_result_kstatus(bh_status_to_kstatus(st));
}

bh_operation_result_t bh_sys_thread_create(bh_syscall_ctx_t *ctx) {
    bharat_sys_thread_create_args_t args;
    bh_status_t st = bh_copy_from_user(&args, (const void *)ctx->regs.arg[0], sizeof(args));
    if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

    bh_process_object_t target;
    kstatus_t kst = bh_syscall_cap_lookup_process(ctx, args.process_cap, CAP_RIGHT_RESOURCE_ALLOC, &target);
    if (kst != K_OK) return bh_op_result_kstatus(kst);

    /* This request has no stack for the thread, and thread_create() would run entry_point
     * with the rights of the kernel. Programs use BH_PROCESS_OP_START_THREAD. */
    return bh_op_result_kstatus(K_ERR_UNSUPPORTED);
}

bh_operation_result_t bh_sys_thread_destroy(bh_syscall_ctx_t *ctx) {
    bh_thread_object_t target;
    kstatus_t kst = bh_syscall_cap_lookup_thread(ctx, (uint32_t)ctx->regs.arg[0], CAP_RIGHT_PROCESS_MANAGE, &target);
    if (kst != K_OK) return bh_op_result_kstatus(kst);

    return bh_op_result_kstatus((kstatus_t)sched_sys_thread_destroy(target.tid));
}

bh_operation_result_t bh_sys_sched_yield(bh_syscall_ctx_t *ctx) {
    bh_thread_yield();
    return bh_op_result_kstatus(K_OK);
}

bh_operation_result_t bh_sys_sched_sleep(bh_syscall_ctx_t *ctx) {
    return bh_op_result_kstatus((kstatus_t)sched_sys_sleep((uint64_t)ctx->regs.arg[0]));
}

bh_operation_result_t bh_sys_sched_set_priority(bh_syscall_ctx_t *ctx) {
    bharat_sys_sched_attr_args_t args;
    bh_status_t st = bh_copy_from_user(&args, (const void *)ctx->regs.arg[0], sizeof(args));
    if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

    bh_thread_object_t target;
    kstatus_t kst = bh_syscall_cap_lookup_thread(ctx, args.thread_cap, CAP_RIGHT_SCHEDULE, &target);
    if (kst != K_OK) return bh_op_result_kstatus(kst);

    if (args.value > ctx->process->priority_limit) return bh_op_result_kstatus(K_ERR_CAP_DENIED);
    return bh_op_result_kstatus((kstatus_t)sched_sys_set_priority(target.tid, (uint32_t)args.value));
}

bh_operation_result_t bh_sys_sched_set_affinity(bh_syscall_ctx_t *ctx) {
    bharat_sys_sched_attr_args_t args;
    bh_status_t st = bh_copy_from_user(&args, (const void *)ctx->regs.arg[0], sizeof(args));
    if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

    bh_thread_object_t target;
    kstatus_t kst = bh_syscall_cap_lookup_thread(ctx, args.thread_cap, CAP_RIGHT_SCHEDULE, &target);
    if (kst != K_OK) return bh_op_result_kstatus(kst);

    return bh_op_result_kstatus((kstatus_t)sched_sys_set_affinity(target.tid, (uint32_t)args.value));
}

bh_operation_result_t bh_sys_vmm_map_page(bh_syscall_ctx_t *ctx) {
    bharat_sys_vmm_map_page_args_t args;
    bh_status_t st = bh_copy_from_user(&args, (const void *)ctx->regs.arg[0], sizeof(args));
    if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

    st = bh_user_range_validate((const void *)args.vaddr, PAGE_SIZE, BH_USER_ACCESS_READ);
    if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

    if (!ctx->process) return bh_op_result_kstatus(K_ERR_DENIED);
    return bh_op_result_kstatus(vm_memory_cap_map_page(ctx->process->security_sandbox_ctx, args.cap_id,
                                                       &kernel_space, (virt_addr_t)args.vaddr, args.flags));
}

bh_operation_result_t bh_sys_vmm_unmap_page(bh_syscall_ctx_t *ctx) {
    bharat_sys_vmm_unmap_page_args_t args;
    bh_status_t st = bh_copy_from_user(&args, (const void *)ctx->regs.arg[0], sizeof(args));
    if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

    st = bh_user_range_validate((const void *)args.vaddr, PAGE_SIZE, BH_USER_ACCESS_READ);
    if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

    if (!ctx->process) return bh_op_result_kstatus(K_ERR_DENIED);
    return bh_op_result_kstatus(vm_memory_cap_unmap_page(ctx->process->security_sandbox_ctx, args.cap_id,
                                                         &kernel_space, (virt_addr_t)args.vaddr));
}

int cap_invoke(uintptr_t cap_id, uintptr_t opcode, uintptr_t arg0, uintptr_t arg1);

bh_operation_result_t bh_sys_cap_invoke(bh_syscall_ctx_t *ctx) {
    bharat_sys_cap_invoke_args_t args;
    bh_status_t st = bh_copy_from_user(&args, (const void *)ctx->regs.arg[0], sizeof(args));
    if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

    return bh_op_result_kstatus((kstatus_t)cap_invoke(args.cap_id, args.opcode, args.arg0, args.arg1));
}

static kstatus_t ipc_status_to_kstatus(int ipc_status) {
    switch (ipc_status) {
        case IPC_OK: return K_OK;
        case IPC_ERR_INVALID: return K_ERR_INVALID_ARG;
        case IPC_ERR_NO_SPACE: return K_ERR_NO_MEMORY;
        case IPC_ERR_QUOTA: return K_ERR_QUOTA_EXCEEDED;
        case IPC_ERR_WOULD_BLOCK: return K_ERR_AGAIN;
        case IPC_ERR_PERM: return K_ERR_DENIED;
        case IPC_ERR_CAP_TRANSFER_NOT_ALLOWED: return K_ERR_CAP_DENIED;
        case IPC_ERR_CAP_INSTALL_FAILED: return K_ERR_INTERNAL_BUG;
        case IPC_ERR_CLOSED: return K_ERR_BAD_STATE;
        case IPC_ERR_TIMEOUT: return K_ERR_TIMEOUT;
        case IPC_ERR_NOTIFIED: return K_ERR_INTERRUPTED;
        case IPC_ERR_CANCELLED: return K_ERR_CANCELLED;
        case IPC_ERR_REVOKED: return K_ERR_CAP_REVOKED;
        default: return K_ERR_INTERNAL_BUG;
    }
}

bh_operation_result_t bh_sys_endpoint_create(bh_syscall_ctx_t *ctx) {
    bharat_sys_endpoint_create_args_t args;
    bh_status_t st = bh_copy_from_user(&args, (const void *)ctx->regs.arg[0], sizeof(args));
    if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

    capability_table_t *table = (capability_table_t *)ctx->process->security_sandbox_ctx;
    if (!table) return bh_op_result_kstatus(K_ERR_DENIED);

    uint32_t send_cap, recv_cap;
    kstatus_t res = ipc_status_to_kstatus(ipc_endpoint_create(table, &send_cap, &recv_cap));
    if (res == K_OK) {
        st = bh_copy_to_user((void *)args.out_send_cap_ptr, &send_cap, sizeof(send_cap));
        if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));
        st = bh_copy_to_user((void *)args.out_recv_cap_ptr, &recv_cap, sizeof(recv_cap));
        if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));
    }
    return bh_op_result_kstatus(res);
}

static ipc_provenance_t ipc_describe_sender(const bh_syscall_ctx_t *ctx,
                                            const capability_table_t *table,
                                            uint32_t reply_cap_to_send,
                                            uint64_t reply_cap_send_rights) {
    return (ipc_provenance_t){
        .sender_pid = ctx->process->process_id,
        .sender_process_object_id = ctx->process->object_id,
        .sender_cspace_id = table->cspace_id,
        .sender_owner_core = table->owner_core,
        .has_provenance = 1U,
        .boot_session_id = bh_boot_session_id(),
        .service_incarnation_id =
            ctx->process->service_id != 0U ? ctx->process->object_id : 0U,
        .reply_cap_to_send = reply_cap_to_send,
        .reply_cap_send_rights = reply_cap_send_rights,
    };
}

/* With its answer a service may have given back the priority of the caller */
static bh_operation_result_t ipc_done(kstatus_t status) {
#if SCHED_HAS_LOANS
    sched_give_way();
#endif
    return bh_op_result_kstatus(status);
}

bh_operation_result_t bh_sys_endpoint_send(bh_syscall_ctx_t *ctx) {
    bharat_sys_endpoint_send_args_t args;
    bh_status_t st = bh_copy_from_user(&args, (const void *)ctx->regs.arg[0], sizeof(args));
    if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

    bh_endpoint_object_t ep;
    kstatus_t kst = bh_syscall_cap_lookup_endpoint(ctx, args.send_cap, CAP_RIGHT_ENDPOINT_SEND, &ep);
    if (kst != K_OK) return bh_op_result_kstatus(kst);

    uint8_t payload[BHARAT_IPC_ENDPOINT_PAYLOAD_MAX];
    if (!args.payload_len || args.payload_len > sizeof(payload))
        return bh_op_result_kstatus(K_ERR_INVALID_ARG);
    st = bh_copy_from_user(payload, (const void *)(uintptr_t)args.payload_ptr, args.payload_len);
    if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

    if (!ctx->process || !ctx->process->security_sandbox_ctx)
        return bh_op_result_kstatus(K_ERR_DENIED);
    capability_table_t *table = (capability_table_t *)ctx->process->security_sandbox_ctx;

    const ipc_provenance_t prov =
        ipc_describe_sender(ctx, table, args.reply_cap_to_send, args.reply_cap_send_rights);

    return ipc_done(
        ipc_status_to_kstatus(ipc_endpoint_send_ex(table, args.send_cap, payload,
                          args.payload_len, args.timeout_ticks, args.cap_to_send, args.cap_send_rights, &prov)));
}

/* Where a message with its envelope goes in the caller's memory */
typedef struct {
    uint32_t payload_capacity;
    uint32_t envelope_capacity;
    uint64_t payload_ptr;
    uint64_t len_ptr;
    uint64_t envelope_ptr;
} ipc_receive_buffers_t;

static kstatus_t ipc_check_receive(bh_syscall_ctx_t *ctx, uint32_t recv_cap,
                                   const ipc_receive_buffers_t *out) {
    if (out->payload_capacity == 0U || out->payload_ptr == 0U || out->len_ptr == 0U ||
        out->envelope_ptr == 0U || out->envelope_capacity < sizeof(bh_ipc_receive_envelope_v1_t)) {
        return K_ERR_INVALID_ARG;
    }
#if UINTPTR_MAX == UINT32_MAX
    if ((out->payload_ptr >> 32) != 0 || (out->len_ptr >> 32) != 0 ||
        (out->envelope_ptr >> 32) != 0) {
        return K_ERR_INVALID_ARG;
    }
#endif
    bh_endpoint_object_t ep;
    kstatus_t kst = bh_syscall_cap_lookup_endpoint(ctx, recv_cap, CAP_RIGHT_ENDPOINT_RECEIVE, &ep);
    if (kst != K_OK) return kst;

    bh_status_t st = bh_user_range_validate((void *)(uintptr_t)out->payload_ptr,
                                            out->payload_capacity, BH_USER_ACCESS_WRITE);
    if (st == BH_OK)
        st = bh_user_range_validate((void *)(uintptr_t)out->len_ptr, sizeof(uint32_t),
                                    BH_USER_ACCESS_WRITE);
    if (st == BH_OK)
        st = bh_user_range_validate((void *)(uintptr_t)out->envelope_ptr,
                                    sizeof(bh_ipc_receive_envelope_v1_t), BH_USER_ACCESS_WRITE);
    return bh_status_to_kstatus(st);
}

/* Call after ipc_check_receive(). payload is room for BHARAT_IPC_ENDPOINT_PAYLOAD_MAX bytes. */
static kstatus_t ipc_receive_to_user(capability_table_t *table, uint32_t recv_cap,
                                     uint64_t timeout_ticks, uint8_t *payload,
                                     const ipc_receive_buffers_t *out) {
    uint32_t capacity = out->payload_capacity < BHARAT_IPC_ENDPOINT_PAYLOAD_MAX
                            ? out->payload_capacity : BHARAT_IPC_ENDPOINT_PAYLOAD_MAX;
    uint32_t len_received = 0;
    bh_ipc_receive_envelope_v1_t envelope = {0};

    kstatus_t res = ipc_status_to_kstatus(ipc_endpoint_receive_envelope(
        table, recv_cap, payload, capacity, &len_received, timeout_ticks, &envelope));
    if (res != K_OK) return res;

    bh_status_t st = bh_copy_to_user((void *)(uintptr_t)out->payload_ptr, payload, len_received);
    if (st == BH_OK)
        st = bh_copy_to_user((void *)(uintptr_t)out->len_ptr, &len_received, sizeof(len_received));
    if (st == BH_OK)
        st = bh_copy_to_user((void *)(uintptr_t)out->envelope_ptr, &envelope, sizeof(envelope));
    if (st == BH_OK) return K_OK;

    /* Rollback any capability installed into the caller's CSpace */
    if (envelope.reply_send_cap != 0U && cap_table_revoke(table, envelope.reply_send_cap) != 0)
        return K_ERR_BAD_STATE;
    if (envelope.authority_cap != 0U && cap_table_revoke(table, envelope.authority_cap) != 0)
        return K_ERR_BAD_STATE;
    return bh_status_to_kstatus(st);
}

bh_operation_result_t bh_sys_endpoint_receive(bh_syscall_ctx_t *ctx) {
    uint32_t selector = (uint32_t)ctx->regs.arg[1];
    if (selector == BH_IPC_RECEIVE_SELECTOR_LEGACY) {
        bharat_sys_endpoint_receive_args_t args;
        bh_status_t st = bh_copy_from_user(&args, (const void *)ctx->regs.arg[0], sizeof(args));
        if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

        bh_endpoint_object_t ep;
        kstatus_t kst = bh_syscall_cap_lookup_endpoint(ctx, args.recv_cap, CAP_RIGHT_ENDPOINT_RECEIVE, &ep);
        if (kst != K_OK) return bh_op_result_kstatus(kst);

        st = bh_user_range_validate((void *)(uintptr_t)args.out_payload_ptr, args.out_payload_capacity, BH_USER_ACCESS_WRITE);
        if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));
        st = bh_user_range_validate((void *)(uintptr_t)args.out_len_ptr, sizeof(uint32_t), BH_USER_ACCESS_WRITE);
        if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));
        if (args.out_received_cap_ptr) {
            st = bh_user_range_validate((void *)(uintptr_t)args.out_received_cap_ptr, sizeof(uint32_t), BH_USER_ACCESS_WRITE);
            if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));
        }

        if (!ctx->process || !ctx->process->security_sandbox_ctx)
            return bh_op_result_kstatus(K_ERR_DENIED);
        capability_table_t *table = (capability_table_t *)ctx->process->security_sandbox_ctx;

        uint8_t payload[BHARAT_IPC_ENDPOINT_PAYLOAD_MAX];
        uint32_t capacity = args.out_payload_capacity < sizeof(payload) ? args.out_payload_capacity : sizeof(payload);
        uint32_t len_received = 0, cap_received = 0;
        kstatus_t res = ipc_status_to_kstatus(ipc_endpoint_receive(table, args.recv_cap, payload,
                                 capacity, &len_received, args.timeout_ticks, &cap_received));

        if (res == K_OK) {
            st = bh_copy_to_user((void *)(uintptr_t)args.out_payload_ptr, payload, len_received);
            if (st != BH_OK) goto legacy_copy_failed;
            st = bh_copy_to_user((void *)(uintptr_t)args.out_len_ptr, &len_received, sizeof(len_received));
            if (st != BH_OK) goto legacy_copy_failed;
            if (args.out_received_cap_ptr) {
                st = bh_copy_to_user((void *)(uintptr_t)args.out_received_cap_ptr, &cap_received, sizeof(cap_received));
                if (st != BH_OK) goto legacy_copy_failed;
            } else if (cap_received && cap_table_revoke(table, cap_received) != 0) {
                return bh_op_result_kstatus(K_ERR_BAD_STATE);
            }
        }
        return ipc_done(res);
legacy_copy_failed:
        /* A transferred handle is never retained silently after failed copyout.
         * Failed revocation leaves the object quarantined in the calling CSpace. */
        if (cap_received && cap_table_revoke(table, cap_received) != 0)
            return bh_op_result_kstatus(K_ERR_BAD_STATE);
        return bh_op_result_kstatus(bh_status_to_kstatus(st));
    } else if (selector == BH_IPC_RECEIVE_SELECTOR_V1) {
        bharat_sys_endpoint_receive_v1_args_t args;
        bh_status_t st = bh_copy_from_user(&args, (const void *)ctx->regs.arg[0], sizeof(args));
        if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

        if (args.version != BH_IPC_RECEIVE_ENVELOPE_VERSION_V1) {
            return bh_op_result_kstatus(K_ERR_INVALID_ARG);
        }
        if (args.struct_size != sizeof(bharat_sys_endpoint_receive_v1_args_t)) {
            return bh_op_result_kstatus(K_ERR_INVALID_ARG);
        }
        if (args.flags != 0U || args.reserved0 != 0U) {
            return bh_op_result_kstatus(K_ERR_INVALID_ARG);
        }
        const ipc_receive_buffers_t out = {
            .payload_capacity = args.out_payload_capacity,
            .envelope_capacity = args.out_envelope_capacity,
            .payload_ptr = args.out_payload_ptr,
            .len_ptr = args.out_len_ptr,
            .envelope_ptr = args.out_envelope_ptr};
        kstatus_t kst = ipc_check_receive(ctx, args.recv_cap, &out);
        if (kst != K_OK) return bh_op_result_kstatus(kst);

        uint8_t payload[BHARAT_IPC_ENDPOINT_PAYLOAD_MAX];
        capability_table_t *table = (capability_table_t *)ctx->process->security_sandbox_ctx;
        return ipc_done(
            ipc_receive_to_user(table, args.recv_cap, args.timeout_ticks, payload, &out));
    } else {
        return bh_op_result_kstatus(K_ERR_INVALID_ARG);
    }
}

static kstatus_t ipc_check_call(bh_syscall_ctx_t *ctx, const bharat_sys_endpoint_call_args_t *args,
                                const ipc_receive_buffers_t *out) {
    if (args->version != BH_ENDPOINT_CALL_VERSION_V1 || args->struct_size != sizeof(*args) ||
        (args->flags & ~BH_ENDPOINT_CALL_F_ANSWER) != 0U || args->payload_len == 0U ||
        args->payload_len > BHARAT_IPC_ENDPOINT_PAYLOAD_MAX) {
        return K_ERR_INVALID_ARG;
    }
#if UINTPTR_MAX == UINT32_MAX
    if ((args->payload_ptr >> 32) != 0 || (args->out_sent_ptr >> 32) != 0) {
        return K_ERR_INVALID_ARG;
    }
#endif
    kstatus_t kst = ipc_check_receive(ctx, args->recv_cap, out);
    if (kst == K_OK && args->out_sent_ptr != 0U) {
        kst = bh_status_to_kstatus(bh_user_range_validate(
            (void *)(uintptr_t)args->out_sent_ptr, sizeof(uint32_t), BH_USER_ACCESS_WRITE));
    }
    return kst;
}

/* False if the capability may still take its slot. A client that is gone has taken the
 * right to answer with it, and what is no such right is left alone. */
static bool ipc_give_up_answer(capability_table_t *table, uint32_t send_cap, bool sent) {
    if (cap_go_home(table) != K_OK) return false;
    if (!sent && cap_table_lookup(table, send_cap, CAP_TYPE_ENDPOINT, CAP_RIGHT_ENDPOINT_SEND,
                                  NULL) != 0) {
        return true;
    }
    const int revoked = cap_table_revoke(table, send_cap);
    return revoked == 0 || revoked == CAP_REVOKE_NO_ENTRY;
}

bh_operation_result_t bh_sys_endpoint_call(bh_syscall_ctx_t *ctx) {
    bharat_sys_endpoint_call_args_t args;
    bh_status_t st = bh_copy_from_user(&args, (const void *)ctx->regs.arg[0], sizeof(args));
    if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

    const ipc_receive_buffers_t out = {
        .payload_capacity = args.out_payload_capacity,
        .envelope_capacity = args.out_envelope_capacity,
        .payload_ptr = args.out_payload_ptr,
        .len_ptr = args.out_len_ptr,
        .envelope_ptr = args.out_envelope_ptr};
    kstatus_t kst = ipc_check_call(ctx, &args, &out);
    if (kst != K_OK) return bh_op_result_kstatus(kst);

    uint8_t payload[BHARAT_IPC_ENDPOINT_PAYLOAD_MAX];
    st = bh_copy_from_user(payload, (const void *)(uintptr_t)args.payload_ptr, args.payload_len);
    if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

    /* Looks up send_cap itself, on this CPU */
    capability_table_t *table = (capability_table_t *)ctx->process->security_sandbox_ctx;
    const ipc_provenance_t prov =
        ipc_describe_sender(ctx, table, args.reply_cap_to_send, args.reply_cap_send_rights);
#if SCHED_HAS_LOANS
    ipc_endpoint_call_begin(table, args.reply_cap_to_send, args.recv_cap);
#endif
    kst = ipc_status_to_kstatus(ipc_endpoint_send_ex(table, args.send_cap, payload,
                                                     args.payload_len, args.send_timeout_ticks,
                                                     args.cap_to_send, args.cap_send_rights, &prov));
    const uint32_t sent = kst == K_OK ? 1U : 0U;

    if ((args.flags & BH_ENDPOINT_CALL_F_ANSWER) != 0U)
        kst = ipc_give_up_answer(table, args.send_cap, sent != 0U) ? K_OK : K_ERR_BAD_STATE;
    if (args.out_sent_ptr != 0U) {
        st = bh_copy_to_user((void *)(uintptr_t)args.out_sent_ptr, &sent, sizeof(sent));
        if (st != BH_OK) kst = bh_status_to_kstatus(st);
    }
    if (kst == K_OK) {
        kst = ipc_receive_to_user(table, args.recv_cap, args.receive_timeout_ticks, payload, &out);
    }
#if SCHED_HAS_LOANS
    ipc_endpoint_call_end(sched_current_thread());
#endif
    return ipc_done(kst);
}

bh_operation_result_t bh_sys_cap_delegate(bh_syscall_ctx_t *ctx) {
    bharat_sys_cap_delegate_args_t args;
    bh_status_t st = bh_copy_from_user(&args, (const void *)ctx->regs.arg[0], sizeof(args));
    if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

    bh_status_t bh_st = bh_syscall_validate_capability(ctx, args.src_cap, CAP_TYPE_NONE, CAP_RIGHT_DELEGATE);
    if (bh_st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(bh_st));

    capability_table_t *table = (capability_table_t *)ctx->process->security_sandbox_ctx;
    if (!table) return bh_op_result_kstatus(K_ERR_DENIED);

    uint32_t out_cap;
    kstatus_t res = (kstatus_t)cap_table_delegate(table, table, args.src_cap, args.requested_rights, &out_cap);
    if (res == K_OK) {
        st = bh_copy_to_user((void *)args.out_cap_ptr, &out_cap, sizeof(out_cap));
        if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));
    }
    return bh_op_result_kstatus(res);
}

#include <bharat/uapi/system/intent.h>

bh_operation_result_t bh_sys_intent_set(bh_syscall_ctx_t *ctx) {
    bharat_sys_intent_args_t args;
    bh_status_t st = bh_copy_from_user(&args, (const void *)ctx->regs.arg[0], sizeof(args));
    if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

    bh_thread_object_t target;
    kstatus_t kst = bh_syscall_cap_lookup_thread(ctx, args.thread_cap, CAP_RIGHT_PROCESS_MANAGE, &target);
    if (kst != K_OK) return bh_op_result_kstatus(kst);

    bharat_intent_t intent;
    st = bh_copy_from_user(&intent, (const void *)args.intent_ptr, sizeof(intent));
    if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

    return bh_op_result_kstatus((kstatus_t)sched_sys_intent_set(target.tid, &intent));
}

bh_operation_result_t bh_sys_intent_get(bh_syscall_ctx_t *ctx) {
    bharat_sys_intent_args_t args;
    bh_status_t st = bh_copy_from_user(&args, (const void *)ctx->regs.arg[0], sizeof(args));
    if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

    bh_thread_object_t target;
    kstatus_t kst = bh_syscall_cap_lookup_thread(ctx, args.thread_cap, CAP_RIGHT_PROCESS_MANAGE, &target);
    if (kst != K_OK) return bh_op_result_kstatus(kst);

    bharat_intent_t intent;
    kstatus_t res = (kstatus_t)sched_sys_intent_get(target.tid, &intent);
    if (res == K_OK) {
        st = bh_copy_to_user((void *)args.intent_ptr, &intent, sizeof(intent));
        if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));
    }
    return bh_op_result_kstatus(res);
}

int sys_mem_alloc_class(size_t size, uint32_t mem_class, uint32_t flags, uint64_t* out_addr);

bh_operation_result_t bh_sys_mem_alloc_class(bh_syscall_ctx_t *ctx) {
    bharat_sys_mem_alloc_args_t args;
    bh_status_t st = bh_copy_from_user(&args, (const void *)ctx->regs.arg[0], sizeof(args));
    if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

    bh_process_object_t target;
    kstatus_t kst = bh_syscall_cap_lookup_process(ctx, args.resource_cap, CAP_RIGHT_RESOURCE_ALLOC, &target);
    if (kst != K_OK) return bh_op_result_kstatus(kst);

    uint64_t out_addr;
    kstatus_t res = (kstatus_t)sys_mem_alloc_class((size_t)args.size, (uint32_t)args.mem_class, (uint32_t)args.flags, &out_addr);
    if (res == K_OK) {
        st = bh_copy_to_user((void *)args.out_addr_ptr, &out_addr, sizeof(out_addr));
        if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));
    }
    return bh_op_result_kstatus(res);
}

int sys_fault_domain_create(const void* attr, uint64_t* out_domain);
int sys_fault_domain_destroy(uint64_t domain);
int sys_fault_domain_attach(uint64_t domain, uint64_t tid);
#include <bharat/uapi/system/fault_domain.h>

bh_operation_result_t bh_sys_fault_domain_create(bh_syscall_ctx_t *ctx) {
    bharat_sys_fault_domain_args_t args;
    bh_status_t st = bh_copy_from_user(&args, (const void *)ctx->regs.arg[0], sizeof(args));
    if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

    bh_process_object_t target;
    kstatus_t kst = bh_syscall_cap_lookup_process(ctx, args.cap_id, CAP_RIGHT_RESOURCE_ALLOC, &target);
    if (kst != K_OK) return bh_op_result_kstatus(kst);

    bharat_fault_domain_attr_t attr;
    st = bh_copy_from_user(&attr, (const void *)args.attr_ptr, sizeof(attr));
    if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

    uint64_t out_domain;
    kstatus_t res = (kstatus_t)sys_fault_domain_create(&attr, &out_domain);
    if (res == K_OK) {
        st = bh_copy_to_user((void *)args.out_domain_ptr, &out_domain, sizeof(out_domain));
        if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));
    }
    return bh_op_result_kstatus(res);
}

bh_operation_result_t bh_sys_fault_domain_destroy(bh_syscall_ctx_t *ctx) {
    void *domain_ref;
    kstatus_t kst = bh_syscall_cap_lookup_fault_domain(ctx, (uint32_t)ctx->regs.arg[0], CAP_RIGHT_FAULT_DOMAIN_MANAGE, &domain_ref);
    if (kst != K_OK) return bh_op_result_kstatus(kst);

    return bh_op_result_kstatus((kstatus_t)sys_fault_domain_destroy((uintptr_t)domain_ref));
}

bh_operation_result_t bh_sys_fault_domain_attach(bh_syscall_ctx_t *ctx) {
    bharat_sys_fault_domain_args_t args;
    bh_status_t st = bh_copy_from_user(&args, (const void *)ctx->regs.arg[0], sizeof(args));
    if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

    void *domain_ref;
    kstatus_t kst = bh_syscall_cap_lookup_fault_domain(ctx, args.cap_id, CAP_RIGHT_FAULT_DOMAIN_MANAGE, &domain_ref);
    if (kst != K_OK) return bh_op_result_kstatus(kst);

    bh_thread_object_t target_thread;
    kst = bh_syscall_cap_lookup_thread(ctx, args.thread_cap, CAP_RIGHT_PROCESS_MANAGE, &target_thread);
    if (kst != K_OK) return bh_op_result_kstatus(kst);

    return bh_op_result_kstatus((kstatus_t)sys_fault_domain_attach((uintptr_t)domain_ref, target_thread.tid));
}

bh_operation_result_t bh_sys_read(bh_syscall_ctx_t *ctx) {
    return bh_op_result_kstatus(K_ERR_UNSUPPORTED);
}

bh_operation_result_t bh_sys_thread_exit(bh_syscall_ctx_t *ctx) {
    bh_thread_t *current = sched_current_thread();
    if (current) {
        /* The program goes on as long as it has other threads */
        if (current->process && current->process->first_thread_id == current->thread_id)
            current->process->first_thread_status = (int32_t)ctx->regs.arg[0];
        sched_note_thread_end();
        (void)sched_mark_thread_terminated(current);
        bh_thread_yield();
        while(1);
    }
    return bh_op_result_kstatus(K_ERR_BAD_STATE);
}

#include "console/console_core.h"
#define BH_CONSOLE_WRITE_MAX_BYTES 4096

bh_operation_result_t bh_sys_write(bh_syscall_ctx_t *ctx) {
    int fd = (int)ctx->regs.arg[0];
    uintptr_t user_buf = ctx->regs.arg[1];
    size_t count = (size_t)ctx->regs.arg[2];

    if (fd != 1 && fd != 2)
        return bh_op_result_kstatus(K_ERR_UNSUPPORTED);

    if (count > BH_CONSOLE_WRITE_MAX_BYTES)
        return bh_op_result_kstatus(K_ERR_INVALID_ARG);

    size_t done = 0;

    while (done < count) {
        char temp[CONSOLE_MAX_RECORD_TEXT - 1];

        size_t n = count - done;
        if (n > sizeof(temp))
            n = sizeof(temp);

        bh_status_t st =
            bh_copy_from_user(temp,
                              (const void *)(user_buf + done),
                              n);

        if (st != BH_OK)
            return done ? bh_op_result_value((long)done) : bh_op_result_kstatus(bh_status_to_kstatus(st));

        console_write_raw(temp, n);
        done += n;
    }

    return bh_op_result_value((long)done);
}

bh_operation_result_t bh_sys_get_subsystem_caps(bh_syscall_ctx_t *ctx) {
    return bh_op_result_kstatus(K_ERR_UNSUPPORTED);
}

#include <bharat/memory/hmem.h>
#include <mm/hmem.h>
#include <mm/prot_domain.h>
#include <mm/tlb.h>
#include <mm/aspace.h>
#include <mm/vm_mapping.h>
#include "lib/base/string.h"

static inline kstatus_t bh_syscall_cap_lookup_hmem(bh_syscall_ctx_t *ctx,
                                                   uintptr_t cap_id,
                                                   uint64_t required_rights,
                                                   bh_hmem_t **out_hmem) {
    if (!ctx || !ctx->process || !ctx->process->security_sandbox_ctx) {
        return K_ERR_DENIED;
    }
    if (!bh_cap_is_valid_encoding((uint32_t)cap_id)) {
        return K_ERR_CAP_INVALID;
    }
    cap_validation_request_t req = {
        .cap_id = (uint32_t)cap_id,
        .expected_object_type = CAP_TYPE_HMEM,
        .required_rights = required_rights,
        .requester_pid = ctx->process->process_id,
        .expected_generation = bh_cap_generation((uint32_t)cap_id)
    };
    capability_entry_t entry;
    kstatus_t st = cap_validate_ex((capability_table_t *)ctx->process->security_sandbox_ctx,
                                   &req, &entry);
    if (st == K_OK) {
        if (out_hmem) {
            *out_hmem = (bh_hmem_t *)(uintptr_t)entry.object_ref;
        }
    }
    return st;
}

#if defined(BHARAT_PROFILE_MPU_ONLY) || defined(PROFILE_MPU_ONLY)

bh_operation_result_t bh_sys_hmem_create(bh_syscall_ctx_t *ctx) {
    (void)ctx;
    return bh_op_result_kstatus(K_ERR_UNSUPPORTED);
}
bh_operation_result_t bh_sys_hmem_destroy(bh_syscall_ctx_t *ctx) {
    (void)ctx;
    return bh_op_result_kstatus(K_ERR_UNSUPPORTED);
}
bh_operation_result_t bh_sys_hmem_query(bh_syscall_ctx_t *ctx) {
    (void)ctx;
    return bh_op_result_kstatus(K_ERR_UNSUPPORTED);
}
bh_operation_result_t bh_sys_hmem_map_cpu(bh_syscall_ctx_t *ctx) {
    (void)ctx;
    return bh_op_result_kstatus(K_ERR_UNSUPPORTED);
}
bh_operation_result_t bh_sys_hmem_unmap_cpu(bh_syscall_ctx_t *ctx) {
    (void)ctx;
    return bh_op_result_kstatus(K_ERR_UNSUPPORTED);
}
bh_operation_result_t bh_sys_hmem_sync_for_cpu(bh_syscall_ctx_t *ctx) {
    (void)ctx;
    return bh_op_result_kstatus(K_ERR_UNSUPPORTED);
}
bh_operation_result_t bh_sys_hmem_sync_for_device(bh_syscall_ctx_t *ctx) {
    (void)ctx;
    return bh_op_result_kstatus(K_ERR_UNSUPPORTED);
}

#else

bh_operation_result_t bh_sys_hmem_create(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->process || !ctx->process->account) {
        return bh_op_result_kstatus(K_ERR_DENIED);
    }
    bh_hmem_create_args_t args;
    bh_status_t st = bh_copy_from_user(&args, (const void *)ctx->regs.arg[0], sizeof(args));
    if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

    if (args.struct_size != sizeof(bh_hmem_create_args_t)) {
        return bh_op_result_kstatus(K_ERR_INVALID_ARG);
    }

    if (args.resource_cap != 0) {
        if (args.resource_cap > UINT32_MAX) {
            return bh_op_result_kstatus(K_ERR_CAP_INVALID);
        }
        bh_process_object_t target;
        kstatus_t kst = bh_syscall_cap_lookup_process(ctx, args.resource_cap, CAP_RIGHT_RESOURCE_ALLOC, &target);
        if (kst != K_OK) return bh_op_result_kstatus(kst);
        if (target.process != ctx->process) {
            return bh_op_result_kstatus(K_ERR_UNSUPPORTED);
        }
    }

    capability_table_t *table = (capability_table_t *)ctx->process->security_sandbox_ctx;
    if (!table) return bh_op_result_kstatus(K_ERR_DENIED);

    uint32_t core = hal_cpu_get_id();
    bh_hmem_t *object = NULL;
    kstatus_t kst = bh_hmem_create_object(&args.desc, args.rights, core,
                                          ctx->process->account, &object);
    if (kst != K_OK) return bh_op_result_kstatus(kst);

    cap_rights_mask_t cap_rights = bh_hmem_rights_to_cap_rights(args.rights);
    uint32_t cap_id = 0;
    int grant_res = cap_table_grant(table, CAP_TYPE_HMEM, (uint64_t)(uintptr_t)object, cap_rights, &cap_id);
    if (grant_res != 0) {
        kstatus_t cleanup = bh_hmem_destroy_object(object);
        if (cleanup != K_OK) return bh_op_result_kstatus(cleanup);
        return bh_op_result_kstatus(K_ERR_NO_RESOURCES);
    }

    args.out_handle = (bharat_hmem_handle_t)cap_id;
    st = bh_copy_to_user((void *)ctx->regs.arg[0], &args, sizeof(args));
    if (st != BH_OK) {
        int revoke = cap_table_revoke(table, cap_id);
        if (revoke != 0) return bh_op_result_kstatus((kstatus_t)revoke);
        kstatus_t cleanup = bh_hmem_destroy_object(object);
        if (cleanup != K_OK) return bh_op_result_kstatus(cleanup);
        return bh_op_result_kstatus(bh_status_to_kstatus(st));
    }

    return bh_op_result_kstatus(K_OK);
}

bh_operation_result_t bh_sys_hmem_destroy(bh_syscall_ctx_t *ctx) {
    uint32_t cap_id = (uint32_t)ctx->regs.arg[0];
    if (cap_id == 0) return bh_op_result_kstatus(K_ERR_INVALID_ARG);

    bh_hmem_t *object = NULL;
    kstatus_t kst = bh_syscall_cap_lookup_hmem(ctx, cap_id, CAP_RIGHT_HMEM_DESTROY, &object);
    if (kst != K_OK) return bh_op_result_kstatus(kst);

    kst = bh_hmem_begin_destroy(object);
    if (kst != K_OK) return bh_op_result_kstatus(kst);

    capability_table_t *table = (capability_table_t *)ctx->process->security_sandbox_ctx;
    if (!table) return bh_op_result_kstatus(K_ERR_DENIED);
    int revoke = cap_table_revoke(table, cap_id);
    if (revoke != 0) {
        kstatus_t cancel = bh_hmem_cancel_destroy(object);
        return bh_op_result_kstatus(cancel == K_OK ? (kstatus_t)revoke : cancel);
    }

    return bh_op_result_kstatus(bh_hmem_destroy_object(object));
}

bh_operation_result_t bh_sys_hmem_query(bh_syscall_ctx_t *ctx) {
    bh_hmem_query_args_t args;
    bh_status_t st = bh_copy_from_user(&args, (const void *)ctx->regs.arg[0], sizeof(args));
    if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

    if (args.struct_size != sizeof(bh_hmem_query_args_t)) {
        return bh_op_result_kstatus(K_ERR_INVALID_ARG);
    }

    bh_hmem_t *object = NULL;
    kstatus_t kst = bh_syscall_cap_lookup_hmem(ctx, (uint32_t)args.hmem_cap, CAP_RIGHT_HMEM_QUERY, &object);
    if (kst != K_OK) return bh_op_result_kstatus(kst);

    memset(&args.out_info, 0, sizeof(args.out_info));
    args.out_info.version = 1U;
    args.out_info.struct_size = sizeof(args.out_info);
    args.out_info.size = object->size;
    args.out_info.alignment = object->alignment;
    args.out_info.usage_flags = object->usage_flags;
    args.out_info.property_flags = object->property_flags;
    args.out_info.content_generation = object->content_generation;
    args.out_info.preferred_domain = object->preferred_domain;
    args.out_info.cpu_map_count = object->cpu_map_count;

    st = bh_copy_to_user((void *)ctx->regs.arg[0], &args, sizeof(args));
    return bh_op_result_kstatus(bh_status_to_kstatus(st));
}

static size_t hmem_mapped_length(const bh_hmem_t *object) {
    return (size_t)((object->size + PAGE_SIZE - 1U) & ~(PAGE_SIZE - 1U));
}

/* Removes the CPU mapping, on request or because its capability is revoked. The
 * object counts as mapped, so that its memory cannot be freed, until no CPU can use
 * the old translation. */
static kstatus_t hmem_end_cpu_mapping(cap_access_t *access) {
    address_space_t *aspace = access->object;
    bh_hmem_t *object = access->context;
    uintptr_t va = (uintptr_t)access->address;
    size_t length = (size_t)access->length;

    if (!access->unmapped) {
        int status = prot_domain_unmap_region(aspace->prot_domain, va, length);
        if (status != K_OK) return (kstatus_t)status;
        access->unmapped = true;
    }
    if (tlb_invalidate_all(aspace, va, length, TLB_INV_RANGE) != 0) return K_ERR_TIMEOUT;
    (void)aspace_region_detach(aspace, va);

    spin_lock(&object->lock);
    object->mapped_user_va = 0;
    object->mapped_aspace = NULL;
    object->cpu_map_count = 0;
    object->content_generation++;
    spin_unlock(&object->lock);
    return K_OK;
}

static kstatus_t hmem_map_cpu(capability_table_t *table, uint32_t pinned_slot,
                              address_space_t *aspace, bh_hmem_t *object, uint32_t access,
                              uintptr_t *out_va) {
    spin_lock(&object->lock);
    if (object->state != BH_HMEM_LIVE) {
        spin_unlock(&object->lock);
        return K_ERR_BAD_STATE;
    }
    if (object->cpu_map_count != 0U) {
        spin_unlock(&object->lock);
        return K_ERR_BUSY;
    }

    if (!aspace || !aspace->prot_domain) {
        spin_unlock(&object->lock);
        return K_ERR_BAD_STATE;
    }

    size_t aligned_len = hmem_mapped_length(object);
    uintptr_t cand_va = 0;
    kstatus_t found = aspace_find_free_from(aspace, 0x40000000U, aligned_len, &cand_va);
    if (found != K_OK) {
        spin_unlock(&object->lock);
        return found;
    }

    uint32_t prot_flags = VM_PROT_USER;
    if (access & BH_HMEM_ACCESS_READ) prot_flags |= VM_PROT_READ;
    if (access & BH_HMEM_ACCESS_WRITE) prot_flags |= VM_PROT_WRITE;
    if (access & BH_HMEM_ACCESS_EXECUTE) prot_flags |= VM_PROT_EXEC;

    cap_access_t mapping = {.end = hmem_end_cpu_mapping, .object = aspace, .context = object,
                            .address = cand_va, .length = aligned_len};
    kstatus_t begin = cap_access_begin(table, pinned_slot, &mapping);
    if (begin != K_OK) {
        spin_unlock(&object->lock);
        return begin;
    }

    int map_ret = prot_domain_map_region(aspace->prot_domain, cand_va, object->pmm_block.phys_addr, aligned_len, prot_flags);
    if (map_ret != 0) {
        cap_access_cancel(aspace, cand_va, aligned_len);
        spin_unlock(&object->lock);
        return K_ERR_NO_MEMORY;
    }

    vm_region_t *out_region = NULL;
    int attach_ret = aspace_region_attach(aspace, cand_va, aligned_len, prot_flags, 0, VM_INHERIT_COPY_META, object->vm_obj, 0, &out_region);
    if (attach_ret != 0) {
        cap_access_cancel(aspace, cand_va, aligned_len);
        prot_domain_unmap_region(aspace->prot_domain, cand_va, aligned_len);
        spin_unlock(&object->lock);
        return (kstatus_t)attach_ret;
    }

    object->mapped_user_va = cand_va;
    object->mapped_aspace = aspace;
    object->cpu_map_count = 1U;
    spin_unlock(&object->lock);
    *out_va = cand_va;
    return K_OK;
}

bh_operation_result_t bh_sys_hmem_map_cpu(bh_syscall_ctx_t *ctx) {
    bh_hmem_map_cpu_args_t args;
    bh_status_t st = bh_copy_from_user(&args, (const void *)ctx->regs.arg[0], sizeof(args));
    if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

    if (args.struct_size != sizeof(bh_hmem_map_cpu_args_t)) {
        return bh_op_result_kstatus(K_ERR_INVALID_ARG);
    }

    if (args.access == 0U ||
        (args.access & ~(BH_HMEM_ACCESS_READ | BH_HMEM_ACCESS_WRITE | BH_HMEM_ACCESS_EXECUTE)) != 0U) {
        return bh_op_result_kstatus(K_ERR_INVALID_ARG);
    }

    if ((args.access & BH_HMEM_ACCESS_WRITE) != 0U && (args.access & BH_HMEM_ACCESS_EXECUTE) != 0U) {
        return bh_op_result_kstatus(K_ERR_DENIED);
    }

    cap_rights_mask_t req_rights = CAP_RIGHT_HMEM_MAP_CPU;
    if (args.access & BH_HMEM_ACCESS_READ) {
        req_rights |= CAP_RIGHT_READ;
    }
    if (args.access & BH_HMEM_ACCESS_WRITE) {
        req_rights |= CAP_RIGHT_WRITE;
    }

    capability_table_t *table = ctx->process ? ctx->process->security_sandbox_ctx : NULL;
    if (!table) return bh_op_result_kstatus(K_ERR_DENIED);
    cap_validation_request_t req = {
        .cap_id = (uint32_t)args.hmem_cap,
        .expected_object_type = CAP_TYPE_HMEM,
        .required_rights = req_rights,
        .requester_pid = ctx->process->process_id,
        .expected_generation = bh_cap_generation((uint32_t)args.hmem_cap)
    };
    if (!bh_cap_is_valid_encoding(req.cap_id)) return bh_op_result_kstatus(K_ERR_CAP_INVALID);
    capability_entry_t entry;
    uint32_t pinned_slot;
    kstatus_t kst = cap_validate_and_pin(table, &req, &entry, &pinned_slot);
    if (kst != K_OK) return bh_op_result_kstatus(kst);

    bh_hmem_t *object = (bh_hmem_t *)(uintptr_t)entry.object_ref;
    address_space_t *aspace = ctx->process->addr_space;
    uintptr_t va = 0;
    kst = hmem_map_cpu(table, pinned_slot, aspace, object, (uint32_t)args.access, &va);
    cap_unpin(table, pinned_slot);
    if (kst != K_OK) return bh_op_result_kstatus(kst);

    args.out_addr = (uint64_t)va;
    st = bh_copy_to_user((void *)ctx->regs.arg[0], &args, sizeof(args));
    if (st != BH_OK) {
        (void)cap_access_end(aspace, va, hmem_mapped_length(object));
    }
    return bh_op_result_kstatus(bh_status_to_kstatus(st));
}

bh_operation_result_t bh_sys_hmem_unmap_cpu(bh_syscall_ctx_t *ctx) {
    bh_hmem_unmap_cpu_args_t args;
    bh_status_t st = bh_copy_from_user(&args, (const void *)ctx->regs.arg[0], sizeof(args));
    if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

    if (args.struct_size != sizeof(bh_hmem_unmap_cpu_args_t)) {
        return bh_op_result_kstatus(K_ERR_INVALID_ARG);
    }

    bh_hmem_t *object = NULL;
    kstatus_t kst = bh_syscall_cap_lookup_hmem(ctx, (uint32_t)args.hmem_cap, CAP_RIGHT_HMEM_MAP_CPU, &object);
    if (kst != K_OK) return bh_op_result_kstatus(kst);

    if (object->cpu_map_count == 0U || object->mapped_aspace == NULL) {
        return bh_op_result_kstatus(K_ERR_BAD_STATE);
    }
    return bh_op_result_kstatus(cap_access_end(object->mapped_aspace, object->mapped_user_va,
                                               hmem_mapped_length(object)));
}

bh_operation_result_t bh_sys_hmem_sync_for_cpu(bh_syscall_ctx_t *ctx) {
    bh_hmem_sync_args_t args;
    bh_status_t st = bh_copy_from_user(&args, (const void *)ctx->regs.arg[0], sizeof(args));
    if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

    if (args.struct_size != sizeof(bh_hmem_sync_args_t)) {
        return bh_op_result_kstatus(K_ERR_INVALID_ARG);
    }

    bh_hmem_t *object = NULL;
    kstatus_t kst = bh_syscall_cap_lookup_hmem(ctx, (uint32_t)args.hmem_cap, CAP_RIGHT_READ, &object);
    if (kst != K_OK) return bh_op_result_kstatus(kst);

    if (args.length == 0U || args.offset > object->size || args.length > object->size - args.offset) {
        return bh_op_result_kstatus(K_ERR_INVALID_ARG);
    }

    if ((object->property_flags & BH_HMEM_PROP_CPU_COHERENT) != 0U) {
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        return bh_op_result_kstatus(K_OK);
    }

    hal_hmem_status_t hst = hal_hmem_sync_range((uintptr_t)object->kernel_mapping + (uintptr_t)args.offset,
                                                (size_t)args.length, HAL_HMEM_SYNC_TO_CPU);
    return bh_op_result_kstatus(hst == HAL_HMEM_OK ? K_OK : K_ERR_BAD_STATE);
}

bh_operation_result_t bh_sys_hmem_sync_for_device(bh_syscall_ctx_t *ctx) {
    bh_hmem_sync_args_t args;
    bh_status_t st = bh_copy_from_user(&args, (const void *)ctx->regs.arg[0], sizeof(args));
    if (st != BH_OK) return bh_op_result_kstatus(bh_status_to_kstatus(st));

    if (args.struct_size != sizeof(bh_hmem_sync_args_t)) {
        return bh_op_result_kstatus(K_ERR_INVALID_ARG);
    }

    bh_hmem_t *object = NULL;
    kstatus_t kst = bh_syscall_cap_lookup_hmem(ctx, (uint32_t)args.hmem_cap, CAP_RIGHT_WRITE, &object);
    if (kst != K_OK) return bh_op_result_kstatus(kst);

    if (args.length == 0U || args.offset > object->size || args.length > object->size - args.offset) {
        return bh_op_result_kstatus(K_ERR_INVALID_ARG);
    }

    if ((object->property_flags & BH_HMEM_PROP_CPU_COHERENT) != 0U) {
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        return bh_op_result_kstatus(K_OK);
    }

    hal_hmem_status_t hst = hal_hmem_sync_range((uintptr_t)object->kernel_mapping + (uintptr_t)args.offset,
                                                (size_t)args.length, HAL_HMEM_SYNC_TO_DEVICE);
    return bh_op_result_kstatus(hst == HAL_HMEM_OK ? K_OK : K_ERR_BAD_STATE);
}

#endif
