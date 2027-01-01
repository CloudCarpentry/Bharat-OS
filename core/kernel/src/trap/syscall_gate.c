#include "trap/syscall_regs.h"
#include "trap/syscall_context.h"
#include "trap/syscall_stats.h"
#include "trap/syscall_status.h"
#include "hal/hal.h"
#include "personality_ops.h"
#include "sched/sched.h"
#include "trap_api.h"
#include "fault_diag.h"
#include "kernel/status.h"
#include "bharat/personality/personality_interface.h"
#include "profile/profile_policy.h"
#include "bh_personality_registry.h"
#include "syscall/syscall_capability.h"
#include "trap_types.h"
#include "bharat_config.h"

long bh_syscall_gate(trap_frame_t *frame, const trap_info_t *info);

#include "trap/syscall_test.h"

bool arch_trap_status_interrupt_enabled(const trap_frame_t *frame);

/* An error of the gate itself, in the numbers of the program's personality */
static long gate_error(bh_personality_id_t personality, kstatus_t status) {
    const personality_ops_t *ops = personality == BH_PERSONALITY_NATIVE
        ? NULL : bh_personality_registry_get_ops(personality);
    return ops && ops->normalize_syscall_return
        ? ops->normalize_syscall_return(bh_op_result_kstatus(status))
        : kstatus_to_native_sysret(status);
}

/*
 * Architecture entry stubs do not own policy and must not manufacture a
 * partially initialized trap description in assembly.  They enter through
 * this fixed-signature bridge, which supplies the normalized syscall origin
 * metadata expected by the common gate.
 */
kstatus_t bh_syscall_entry_dispatch(trap_frame_t *frame, bh_syscall_return_context_t *ret) {
    if (!frame || !ret) return K_ERR_INVALID_ARG;

    ret->pc = frame->pc;
    ret->sp = frame->sp;
    ret->status = frame->status;
    ret->origin = TRAP_ORIGIN_USER;
    ret->flags = 0;
    ret->disposition = BH_SYSCALL_RETURN_FAULT;

    const trap_info_t info = {
        .trap_class = TRAP_CLASS_SYSCALL,
        .origin = ret->origin,
        .ip = ret->pc,
        .sp = ret->sp,
        .arch_code = frame->cause,
        .interrupt_enabled = arch_trap_status_interrupt_enabled(frame),
    };

    kstatus_t begun = bh_syscall_begin_kernel_work(frame);
    bh_thread_t *thread = sched_current_thread();
    long result = begun == K_OK
        ? bh_syscall_gate(frame, &info)
        : gate_error(thread && thread->process
                         ? (bh_personality_id_t)thread->process->personality.kind
                         : BH_PERSONALITY_NATIVE, begun);
    sched_end_kernel_work();

    ret->result = result;
    if (frame->type != TRAP_TYPE_SYNC ||
        (thread && __atomic_load_n(&thread->notice, __ATOMIC_ACQUIRE))) {
        /* What may change the registers of the program does it in the frame */
        if (frame->type == TRAP_TYPE_SYNC) arch_trap_set_syscall_return(frame, (uintptr_t)result);
        trap_before_user_return(frame);
        ret->pc = frame->pc;
        ret->sp = frame->sp;
        ret->status = frame->status;
        ret->result = arch_trap_get_syscall_return(frame);
        if (frame->type != TRAP_TYPE_SYNC) ret->flags |= BH_SYSCALL_RETURN_ALL_REGISTERS;
    }

    const personality_ops_t *ops = NULL;
    if (thread && thread->process) {
        ops = bh_personality_registry_get_ops((bh_personality_id_t)thread->process->personality.kind);
    }

    // Fail closed if compatibility personality has no normalization hook
    if (thread && thread->process && thread->process->personality.kind != BH_PERSONALITY_NATIVE) {
        if (!ops || !ops->normalize_syscall_return) {
            ret->disposition = BH_SYSCALL_RETURN_FAULT;
            return K_ERR_UNSUPPORTED;
        }
    }

    ret->disposition = BH_SYSCALL_RETURN_USER;

#if defined(BHARAT_ENABLE_TEST_HOOKS)
    bh_syscall_test_apply_return_fault(ret);
#endif

    return K_OK;
}

__attribute__((noreturn)) void
bh_syscall_rejected_return_handoff(bh_syscall_return_disposition_t disposition) {
    (void)disposition;
    bh_thread_t *thread = sched_current_thread();

    if (thread) {
        /* Both dispositions reject the corrupted userspace continuation.  The
         * scheduler's existing terminated-thread fault path owns teardown. */
        thread_raise_fault(thread, THREAD_FAULT_SEGV);
    }

    /* A rejected context has no legal userspace return.  Keep kernel GS/CPL0
     * state and continue yielding even if a scheduler backend returns here. */
    for (;;) {
        sched_reschedule();
    }
}

kstatus_t bh_syscall_policy_check(bh_syscall_ctx_t *ctx, const bh_syscall_meta_t *desc) {
    if (!ctx || !desc) return K_ERR_INVALID_ARG;
    kstatus_t status = K_OK;

    // 1. Personality and Profile Allowlist
    if (!bh_profile_allows_personality(ctx->personality)) {
        return K_ERR_DENIED;
    }

    // 2. CAP_REQUIRED check: Enforce capability metadata centrally
    if (desc->cap_source_kind == BH_SYS_CAP_SOURCE_IMPLICIT_PROCESS) {
        if (!ctx->process) {
            return K_ERR_DENIED;
        }
    } else if (desc->cap_source_kind == BH_SYS_CAP_SOURCE_IMPLICIT_THREAD) {
        if (!ctx->thread) {
            return K_ERR_DENIED;
        }
    }

    if (desc->flags & BH_SYSCALL_F_CAP_REQUIRED) {
        if (desc->cap_arg_index != BH_SYS_CAP_INDEX_NONE) {
            if (desc->cap_arg_index >= desc->arg_count) {
                return K_ERR_BAD_STATE; // Metadata error
            }

            uint32_t cap_id = (uint32_t)ctx->regs.arg[desc->cap_arg_index];
            bh_status_t bh_st = bh_syscall_validate_capability(ctx, cap_id,
                                                               desc->required_cap_type,
                                                               desc->required_rights);
            if (bh_st != BH_OK) {
                // Map BH_ERR back to kstatus for policy check result
                // This is a bit circular but ensures the gate returns the right sysret
                return K_ERR_DENIED;
            }
        }
    }

    if (status == K_OK && (desc->flags & BH_SYSCALL_F_FAST)) {
        if (desc->flags & (BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_SERVICE_CALL)) {
            status = K_ERR_INVALID_ARG;
        }
        // Fast path syscalls must not perform usercopy
        if (status == K_OK && (desc->flags & (BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE))) {
            status = K_ERR_INVALID_ARG;
        }
    }

    // 4. Profile-based trait enforcement
    if (status == K_OK) {
        // Deny blocking syscalls if profile forbids them
        if ((desc->flags & BH_SYSCALL_F_BLOCKING) && !bh_profile_allows_blocking_syscall()) {
            status = K_ERR_DENIED;
        }

        // Deny service calls on MPU-only/Tiny profiles if not service-rich
        if ((desc->flags & BH_SYSCALL_F_SERVICE_CALL) && !bh_profile_has_trait(BH_PROFILE_TRAIT_SERVICE_RICH)) {
            status = K_ERR_DENIED;
        }
    }

    return status;
}

const bh_personality_syscall_table_t *personality_get_syscall_table(bh_personality_id_t id) {
    switch (id) {
        case BH_PERSONALITY_NATIVE: {
            extern const bh_personality_syscall_table_t native_personality;
            return &native_personality;
        }
#if BHARAT_ENABLE_COMPAT_LINUX
        case BH_PERSONALITY_LINUX: {
            extern const bh_personality_syscall_table_t bh_linux_syscall_table;
            return &bh_linux_syscall_table;
        }
#endif
#if defined(BHARAT_PERSONALITY_ANDROID)
        case BH_PERSONALITY_ANDROID:
#if BHARAT_ENABLE_SUBSYS_ANDROID
            return personality_android_get_table();
#else
            return NULL;
#endif
            break;
#endif
#if defined(BHARAT_PERSONALITY_WINDOWS)
        case BH_PERSONALITY_WINDOWS_NT:
#if BHARAT_ENABLE_SUBSYS_WINDOWS
            return personality_windows_get_table();
#else
            return NULL;
#endif
            break;
#endif
        default:
            return NULL;
    }
    return 0;
}

/* nr is the place in the table, see entry_of */
static bool gate_has_call(const bh_personality_syscall_table_t *table, uintptr_t nr) {
    return table->table && nr < table->entry_count && table->table[nr].nr == nr &&
           table->table[nr].handler;
}

kstatus_t bh_syscall_begin_kernel_work(const trap_frame_t *frame) {
    const bh_thread_t *thread = sched_current_thread();
    bh_syscall_regs_t regs;

    if (thread && thread->process && arch_trap_extract_syscall(frame, &regs) == K_OK) {
        const bh_personality_syscall_table_t *table = personality_get_syscall_table(
            (bh_personality_id_t)thread->process->personality.kind);
        if (table && table->entry_of) regs.nr = table->entry_of(regs.nr);
        /* To refuse a call takes no other CPU. C libraries try calls that may not exist. */
        if (table && (!gate_has_call(table, regs.nr) ||
                      (table->runs_on_any_cpu && table->runs_on_any_cpu((uint32_t)regs.nr)))) {
            sched_begin_kernel_work_here();
            return K_OK;
        }
    }
    return sched_begin_kernel_work();
}

long bh_syscall_gate(trap_frame_t *frame, const trap_info_t *info) {
    if (!frame || !info) {
        return kstatus_to_native_sysret(K_ERR_INVALID_ARG);
    }
    bh_syscall_ctx_t ctx = {.frame = frame};
    ctx.thread = sched_current_thread();
    if (ctx.thread) {
        ctx.process = ctx.thread->process;
        if (ctx.process) {
            ctx.personality = (bh_personality_id_t)ctx.process->personality.kind;
        } else {
            ctx.personality = ctx.thread->personality;
        }
    } else {
        return kstatus_to_native_sysret(K_ERR_DENIED);
    }
    if (!ctx.process) {
        return kstatus_to_native_sysret(K_ERR_DENIED);
    }

    if (arch_trap_extract_syscall(frame, &ctx.regs) != K_OK) {
        return kstatus_to_native_sysret(K_ERR_INVALID_ARG);
    }
    fault_diag_record_syscall(ctx.regs.nr);

    const bh_personality_syscall_table_t *table = personality_get_syscall_table(ctx.personality);
    if (table && table->entry_of) ctx.regs.nr = table->entry_of(ctx.regs.nr);
    /* Metadata-driven Fail Closed Dispatch */
    if (!table || !gate_has_call(table, ctx.regs.nr)) {
        return gate_error(ctx.personality, K_ERR_INVALID_SYSCALL);
    }

    const bh_syscall_meta_t *desc = &table->table[ctx.regs.nr];

    /* Argument count validation */
    if (desc->arg_count > 6) {
        return kstatus_to_native_sysret(K_ERR_INVALID_ARG);
    }

    ctx.desc = desc;

    uint32_t core_id = hal_cpu_get_id();
    bh_syscall_stats_inc_total(core_id);
    if (desc->flags & BH_SYSCALL_F_FAST) {
        bh_syscall_stats_inc_fast(core_id);
    } else {
        bh_syscall_stats_inc_slow(core_id);
    }

    /* Production Policy and Security Checks */
    kstatus_t policy_st = bh_syscall_policy_check(&ctx, desc);
    if (policy_st != K_OK) {
        bh_syscall_stats_inc_denied(core_id);
        return gate_error(ctx.personality, policy_st);
    }

    /* Personality-specific translation */
    bh_operation_result_t op_res = desc->handler(&ctx);

    const personality_ops_t *ops = bh_personality_registry_get_ops(ctx.personality);
    if (ops && ops->normalize_syscall_return) {
        return ops->normalize_syscall_return(op_res);
    }

    if (ctx.personality == BH_PERSONALITY_NATIVE) {
        /* Native remains available when optional compatibility personalities
         * are disabled. Internal KSTATUS values must still cross the stable
         * native status boundary (for example AGAIN -> BH_ERR_TRY_AGAIN). */
        if (op_res.domain == BH_STATUS_DOMAIN_KSTATUS) {
            return kstatus_to_native_sysret((kstatus_t)op_res.value);
        }
        return op_res.value;
    } else {
        /* Compatibility personality: result should be translated to personality-specific errno */
        /* If no explicit normalization hook, use native fallback but this might be wrong for Linux */
        if (op_res.domain == BH_STATUS_DOMAIN_KSTATUS) {
            return kstatus_to_native_sysret((kstatus_t)op_res.value);
        }
        return op_res.value;
    }
    return 0;
}
