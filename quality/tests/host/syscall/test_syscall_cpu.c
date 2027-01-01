#include <assert.h>
#include <bharat/uapi/syscall/bh_syscall_numbers.h>
#include <stdio.h>

#include "capability.h"
#include "personality_ops.h"
#include "profile/profile_policy.h"
#include "sched/sched.h"
#include "syscall/syscall_capability.h"
#include "trap/syscall_context.h"
#include "trap/syscall_stats.h"
#include "trap/syscall_status.h"

/*
 * On which CPU a system call runs. Uses the real gate and the real native table: a call
 * runs where the program is only if it uses nothing that the program's home CPU owns.
 */

static bh_process_t g_process;
static bh_thread_t g_thread = {.process = &g_process};
static bool g_has_thread = true;
static uintptr_t g_nr;
static uint32_t g_went_home;
static uint32_t g_stayed;

#define HANDLER(name)                                    \
    bh_operation_result_t name(bh_syscall_ctx_t *ctx) {  \
        (void)ctx;                                       \
        return bh_op_result_kstatus(K_OK);               \
    }
HANDLER(bh_sys_nop)
HANDLER(bh_sys_thread_create)
HANDLER(bh_sys_thread_destroy)
HANDLER(bh_sys_sched_yield)
HANDLER(bh_sys_vmm_map_page)
HANDLER(bh_sys_vmm_unmap_page)
HANDLER(bh_sys_cap_invoke)
HANDLER(bh_sys_endpoint_create)
HANDLER(bh_sys_endpoint_send)
HANDLER(bh_sys_endpoint_receive)
HANDLER(bh_sys_cap_delegate)
HANDLER(bh_sys_sched_sleep)
HANDLER(bh_sys_sched_set_priority)
HANDLER(bh_sys_sched_set_affinity)
HANDLER(bh_sys_intent_set)
HANDLER(bh_sys_intent_get)
HANDLER(bh_sys_mem_alloc_class)
HANDLER(bh_sys_fault_domain_create)
HANDLER(bh_sys_fault_domain_destroy)
HANDLER(bh_sys_fault_domain_attach)
HANDLER(bh_sys_read)
HANDLER(bh_sys_write)
HANDLER(bh_sys_get_subsystem_caps)
HANDLER(bh_sys_thread_exit)
HANDLER(bh_sys_time_get)
HANDLER(bh_sys_endpoint_call)
HANDLER(bh_sys_hmem_create)
HANDLER(bh_sys_hmem_destroy)
HANDLER(bh_sys_hmem_query)
HANDLER(bh_sys_hmem_map_cpu)
HANDLER(bh_sys_hmem_unmap_cpu)
HANDLER(bh_sys_hmem_sync_for_cpu)
HANDLER(bh_sys_hmem_sync_for_device)

bh_thread_t *sched_current_thread(void) { return g_has_thread ? &g_thread : NULL; }
kstatus_t sched_begin_kernel_work(void) {
    ++g_went_home;
    return K_ERR_DEV_OFFLINE;
}
void sched_begin_kernel_work_here(void) { ++g_stayed; }
kstatus_t arch_trap_extract_syscall(const trap_frame_t *frame, bh_syscall_regs_t *out) {
    (void)frame;
    *out = (bh_syscall_regs_t){.nr = g_nr};
    return K_OK;
}

/* Only the parts of the gate behind the choice of the CPU use these. */
void sched_end_kernel_work(void) {}
void sched_reschedule(void) {}
kstatus_t thread_raise_fault(bh_thread_t *thread, thread_fault_t fault) {
    (void)thread;
    (void)fault;
    return K_OK;
}
bool arch_trap_status_interrupt_enabled(const trap_frame_t *frame) {
    (void)frame;
    return true;
}
uint32_t hal_cpu_get_id(void) { return 0U; }

static void run(uint32_t kind, uintptr_t nr, bool stays) {
    trap_frame_t frame = {0};
    g_process.personality.kind = kind;
    g_nr = nr;
    g_went_home = 0U;
    g_stayed = 0U;
    /* The home CPU does not answer here, so only a call that needs it fails. */
    assert(bh_syscall_begin_kernel_work(&frame) == (stays ? K_OK : K_ERR_DEV_OFFLINE));
    assert(g_stayed == (stays ? 1U : 0U) && g_went_home == (stays ? 0U : 1U));
}

/* A call that the kernel does not have is refused where the program is */
static bool exists(uintptr_t nr) {
    extern const bh_personality_syscall_table_t native_personality;
    return nr < native_personality.entry_count && native_personality.table[nr].handler;
}

int main(void) {
    for (uintptr_t nr = 0; nr < 1024U; ++nr) {
        const bool stays = !exists(nr) || nr == BH_SYS_NOP || nr == BH_SYS_SCHED_YIELD ||
                           nr == BH_SYS_SCHED_SLEEP || nr == BH_SYS_TIME_GET ||
                           nr == BH_SYS_ENDPOINT_SEND || nr == BH_SYS_ENDPOINT_RECEIVE ||
                           nr == BH_SYS_ENDPOINT_CALL || nr == BH_SYS_CAPABILITY_INVOKE;
        run(BH_PERSONALITY_NATIVE, nr, stays);
        run(BH_PERSONALITY_LINUX, nr, false);
    }
    if (sizeof(uintptr_t) > sizeof(uint32_t)) {
        run(BH_PERSONALITY_NATIVE, UINTPTR_MAX - UINT32_MAX + BH_SYS_NOP, true);
    }
    g_has_thread = false;
    run(BH_PERSONALITY_NATIVE, BH_SYS_NOP, false);

    /* Other CPUs keep copies of some capabilities, and the handler has to look them
     * up: the entry code would use the CSpace of the program. */
    extern const bh_personality_syscall_table_t native_personality;
    for (uint32_t i = 0; i < native_personality.entry_count; ++i) {
        const bh_syscall_meta_t *call = &native_personality.table[i];
        assert(!native_personality.runs_on_any_cpu(call->nr) ||
               ((call->cap_source_kind == BH_SYS_CAP_SOURCE_NONE ||
                 ((call->required_cap_type == CAP_TYPE_ENDPOINT || call->nr == BH_SYS_CAPABILITY_INVOKE) &&
                  call->cap_val_phase == BH_SYS_CAP_VAL_AFTER_USERCOPY)) &&
                (call->flags & (BH_SYSCALL_F_CAP_REQUIRED | BH_SYSCALL_F_SERVICE_CALL)) == 0U));
    }
    printf("test_syscall_cpu passed\n");
    return 0;
}
