#include <bharat/uapi/bootstrap/rt_task.h>
#include <bharat/uapi/bootstrap/service_launch.h>
#include <bharat/uapi/init/bootstrap.h>
#include <compute_check.h>
#include <ipc_user.h>
#include <service_identity_check.h>
#include <thread_check.h>
#include <time_budget_check.h>
#if BH_RT_HAS_RESERVED_OBJECTS
#include <reserved_objects_check.h>
#endif
#if defined(BH_RT_HAS_LOCK_TIME)
#include <lock_time_check.h>
#endif
#if defined(BHARAT_RESPONSE_BENCHMARK)
#include "response_bench.h"
#endif

#if defined(BH_RT_HAS_ASKERS)
#include <machine_link.h>
#endif
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SCRATCH_WORDS 64U
#define REPORTS_BEFORE_SILENCE 5U

/* First byte of this program's image, and so of its memory block */
extern const char __ehdr_start[] __attribute__((visibility("hidden")));

static uint32_t g_scratch[SCRATCH_WORDS];
static const uint32_t g_first = 0x52545431U;
static const uint32_t g_second = 0x52545432U;
static const uint32_t *volatile g_pointers[] = {&g_first, &g_second};

static uint32_t g_role;
static uint32_t g_event_cap;
static uint32_t g_process_cap;

static void report(uint32_t type, int32_t status) {
    const bh_bootstrap_service_event_t event = {
        .version = BH_BOOTSTRAP_SERVICE_ABI,
        .type = type,
        .service_id = g_role,
        .status = status,
    };
    (void)ipc_endpoint_send(g_event_cap, &event, sizeof(event), 0, 0, 0);
}

static __attribute__((noreturn)) void stop(int32_t status) {
    if (status != 0) report(BH_BOOTSTRAP_EVENT_FAILED, status);
    bh_process_exit(g_process_cap, status);
}

static bool scratch_holds(uint32_t value) {
    for (uint32_t i = 0; i < SCRATCH_WORDS; ++i) {
        if (((volatile uint32_t *)g_scratch)[i] != value) return false;
    }
    return true;
}

/* Only the first program may use the watchdog. This one was given all that can be passed on. */
static bool watchdog_is_out_of_reach(uint32_t cap) {
    bh_watchdog_info_t info;
    for (uint32_t opcode = BH_BOOTSTRAP_OP_ARM_WATCHDOG; opcode <= BH_BOOTSTRAP_OP_QUERY_WATCHDOG; ++opcode) {
        bharat_sys_cap_invoke_args_t args = {
            .cap_id = cap, .opcode = opcode, .arg0 = 600000U, .arg1 = (uintptr_t)&info};
        if (bh_syscall(SYSCALL_CAPABILITY_INVOKE, (long)(uintptr_t)&args, 0, 0, 0, 0, 0) == 0) return false;
    }
    return true;
}

#if defined(BH_RT_HAS_ASKERS)
static int32_t run_asks(const bh_share_child_t *self) {
    bh_machine_asker_t asker = {0};
    if (ipc_endpoint_create(&asker.answer_cap, &asker.receive_cap) != 0) return 100;
    if (!bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, 0)) return 101;
    if (!bh_share_receive(self, BH_BUDGET_MSG_GO, &asker.hub_cap) || asker.hub_cap == 0U) return 102;
    for (;;) {
        bh_sensor_sample_t sample;
        uint64_t sender = 0;
        if (!bh_machine_ask(&asker, BH_SHARE_TICKS, &sample, &sender)) return 103;
    }
}
#endif

/* What init and rt-supervisor check in the same way, see the headers. Returns the step that
 * failed, or 0. */
static int run_shared_check(const void *argument) {
    const bharat_user_startup_t *startup = argument;
    const bh_share_child_t self = {
        .process_cap = g_process_cap,
        .receive_cap = (uint32_t)startup->bootstrap.service_receive_endpoint,
        .event_cap = g_event_cap};
    const bh_limit_starts_t starts = {
        .bootstrap_cap = (uint32_t)startup->bootstrap.bootstrap_cap,
        .mode = BH_RT_TASK_ROLE_SHARE, .module = BH_RT_TASK_MODULE};
    switch (g_role) {
    case BH_RT_TASK_ROLE_SHARE: return bh_share_run_child(&self);
    case BH_RT_TASK_ROLE_GREEDY: return bh_limit_run_child(&self, &starts);
    case BH_RT_TASK_ROLE_PRIVATE: return bh_private_run_child(&self);
    case BH_RT_TASK_ROLE_IDENTITY:
        return bh_identity_run_child(&self, startup->bootstrap.boot_session_id);
#if BH_RT_HAS_RESERVED_OBJECTS
    case BH_RT_TASK_ROLE_CAPABILITIES: return bh_reserved_run_child(&self);
#endif
#if defined(BHARAT_RESPONSE_BENCHMARK)
    case BH_RT_TASK_ROLE_RESPONSE: return response_run_child(&self, startup->bootstrap.home_core_id);
#endif
#if defined(BH_RT_HAS_LOCK_TIME)
    case BH_RT_TASK_ROLE_LOCK: return bh_lock_time_run_child(&self, startup->bootstrap.home_core_id);
#endif
    case BH_RT_TASK_ROLE_RUNAWAY: return bh_budget_run_child(&self, true);
#if BH_BUDGET_REQUIRED
    case BH_RT_TASK_ROLE_CALLS: return bh_budget_run_calls(&self);
#endif
#if defined(BH_RT_HAS_ASKERS)
    case BH_RT_TASK_ROLE_ASKS: return run_asks(&self);
#endif
    case BH_RT_TASK_ROLE_PERIODIC: return bh_budget_run_child(&self, false);
    default: return bh_thread_run_child(&self, startup->bootstrap.online_core_mask,
                                        startup->bootstrap.home_core_id);
    }
}

void _start(const bharat_user_startup_t *startup) {
    if (!startup || startup->abi_version != 1U || startup->struct_size != sizeof(*startup)) {
        stop(1);
    }
    g_role = startup->bootstrap.flags;
    g_event_cap = (uint32_t)startup->bootstrap.system_control_endpoint;
    g_process_cap = (uint32_t)startup->bootstrap.self_process_cap;

    if (g_role == BH_RT_TASK_ROLE_SHARE || g_role == BH_RT_TASK_ROLE_GREEDY ||
        g_role == BH_RT_TASK_ROLE_IDENTITY || g_role == BH_RT_TASK_ROLE_PRIVATE || g_role == BH_RT_TASK_ROLE_THREADS ||
        g_role == BH_RT_TASK_ROLE_RUNAWAY || g_role == BH_RT_TASK_ROLE_PERIODIC ||
        (BH_BUDGET_REQUIRED && g_role == BH_RT_TASK_ROLE_CALLS) ||
#if defined(BH_RT_HAS_LOCK_TIME)
        g_role == BH_RT_TASK_ROLE_LOCK ||
#endif
#if defined(BH_RT_HAS_ASKERS)
        g_role == BH_RT_TASK_ROLE_ASKS ||
#endif
#if defined(BHARAT_RESPONSE_BENCHMARK)
        g_role == BH_RT_TASK_ROLE_RESPONSE ||
#endif
        (BH_RT_HAS_RESERVED_OBJECTS && g_role == BH_RT_TASK_ROLE_CAPABILITIES)) {
        /* This program has no crt0, which does it for others */
        stop(bh_thread_storage_run(g_process_cap, run_shared_check, startup));
    }

    const char *outside = __ehdr_start - sizeof(uint32_t);
    if (g_role == BH_RT_TASK_ROLE_INTRUDER) {
        report(BH_BOOTSTRAP_EVENT_BOUND, 0);
        (void)*(const volatile uint32_t *)outside;
        stop(2); /* only reached if the read was allowed */
    }

    /* The program runs at an address that the kernel chose, in cleared memory */
    if (*g_pointers[0] != g_first || *g_pointers[1] != g_second) stop(3);
    if (!scratch_holds(0U)) stop(4);
    /* The kernel must not read another program's memory on this one's behalf */
    if (bh_syscall(SYSCALL_WRITE, 1, (long)(uintptr_t)outside, 1, 0, 0, 0) >= 0) stop(5);

    const uint32_t pattern = (uint32_t)(uintptr_t)__ehdr_start;
    for (uint32_t i = 0; i < SCRATCH_WORDS; ++i) g_scratch[i] = pattern;
    report(BH_BOOTSTRAP_EVENT_READY, 0);

    if (g_role == BH_RT_TASK_ROLE_COMPUTE) {
        const uint64_t expected = bh_compute_checksum();
        for (uint32_t i = 1;; ++i) {
            if (bh_compute_checksum() != expected || !scratch_holds(pattern)) stop(7);
            /* Shows progress, with a system call from a CPU that is not the program's home.
             * Computes for longer than a timer tick in between: a tick often resumes the
             * program, and none would interrupt it if it always finished before the next.
             * Then sleeps: it outranks the kernel's per-core threads, and neither the report
             * nor anything else here would let them run on this CPU. */
            if (i % 64U == 0U) {
                report(BH_BOOTSTRAP_EVENT_READY, 0);
                (void)bh_syscall(SYSCALL_SCHED_SLEEP, 1, 0, 0, 0, 0, 0);
            }
        }
    }

    if (g_role == BH_RT_TASK_ROLE_SILENT &&
        (!watchdog_is_out_of_reach((uint32_t)startup->bootstrap.bootstrap_cap) ||
         !watchdog_is_out_of_reach((uint32_t)startup->bootstrap.self_process_cap))) stop(8);

    for (uint32_t reports = 0;;) {
        if (g_role == BH_RT_TASK_ROLE_HEARTBEAT ||
            (g_role == BH_RT_TASK_ROLE_SILENT && reports < REPORTS_BEFORE_SILENCE)) {
            report(BH_BOOTSTRAP_EVENT_READY, 0);
            ++reports;
        }
        (void)bh_syscall(SYSCALL_SCHED_SLEEP, 10, 0, 0, 0, 0, 0);
        if (!scratch_holds(pattern)) stop(6);
    }
}
