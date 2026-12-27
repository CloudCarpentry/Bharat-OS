#include <capability.h>
#include "trap/syscall_context.h"
#include <bharat/uapi/syscall/bh_syscall_numbers.h>
#include <bharat/uapi/capability/rights.h>
#include "capability.h"


extern bh_operation_result_t bh_sys_nop(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_thread_create(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_thread_destroy(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_sched_yield(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_sched_sleep(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_sched_set_priority(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_sched_set_affinity(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_vmm_map_page(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_vmm_unmap_page(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_cap_invoke(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_endpoint_create(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_endpoint_send(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_endpoint_receive(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_endpoint_call(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_cap_delegate(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_intent_set(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_intent_get(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_mem_alloc_class(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_fault_domain_create(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_fault_domain_destroy(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_fault_domain_attach(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_read(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_write(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_get_subsystem_caps(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_thread_exit(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_time_get(bh_syscall_ctx_t *ctx);

extern bh_operation_result_t bh_sys_hmem_create(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_hmem_destroy(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_hmem_query(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_hmem_map_cpu(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_hmem_unmap_cpu(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_hmem_sync_for_cpu(bh_syscall_ctx_t *ctx);
extern bh_operation_result_t bh_sys_hmem_sync_for_device(bh_syscall_ctx_t *ctx);

static const bh_syscall_meta_t native_syscall_table[] = {
#include <personalities/native/native_syscall_table.inc>
};

/* The rest change the CSpace or the address space of the program, or use capabilities of
 * which other CPUs keep no copies. All that belongs to the home CPU. These calls reach the
 * program's memory from here, see user_range.c, and its endpoints, see cap_copies.c.
 * CAPABILITY_INVOKE goes home by itself unless the operation can be done here. */
static bool native_runs_on_any_cpu(uint32_t nr) {
    switch (nr) {
    case BH_SYS_NOP:
    case BH_SYS_SCHED_YIELD:
    case BH_SYS_SCHED_SLEEP:
    case BH_SYS_TIME_GET:
    case BH_SYS_ENDPOINT_SEND:
    case BH_SYS_ENDPOINT_RECEIVE:
    case BH_SYS_ENDPOINT_CALL:
    case BH_SYS_CAPABILITY_INVOKE: /* most operations go home, see cap_invoke() */
        return true;
    default:
        return false;
    }
}

const bh_personality_syscall_table_t native_personality = {
    .name = "native",
    .abi_version = BHARAT_SYSCALL_ABI_VERSION,
    .entry_count = BH_SYSCALL_COUNT,
    .table = native_syscall_table,
    .runs_on_any_cpu = native_runs_on_any_cpu,
};



_Static_assert(BH_SYS_ENDPOINT_CALL < 256,
               "highest syscall exceeds reserved core range (256)");
