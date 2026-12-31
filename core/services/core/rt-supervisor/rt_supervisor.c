#include <bharat/uapi/bootstrap/root_launch.h>
#include <bharat/uapi/bootstrap/rt_task.h>
#include <bharat/uapi/bootstrap/service_launch.h>
#include <bharat/uapi/init/bootstrap.h>
#include <bharat/uapi/syscall_nr.h>
#include <bharat/uapi/syscall/bh_syscall.h>
#include <executable_check.h>
#include <ipc_user.h>
#include <libc_check.h>
#include <thread_check.h>
#include <time_budget_check.h>
#if BH_RT_KEEPS_SYSTEM_TIME
#include <system_time_check.h>
#endif
#if BH_RT_KEEPS_LOCK_TIME
#include <lock_time_check.h>
#endif
#include "rt_programs.h"
#include "rt_watchdog.h"
#if BH_RT_HAS_RESERVED_OBJECTS
#include <reserved_objects_check.h>
#endif
#if defined(BHARAT_RESPONSE_BENCHMARK)
#include "response_bench.h"
#endif
#if BH_RT_HAS_SUPERVISION
#include "rt_services.h"
#endif
#if BH_RT_HAS_CONVEYOR
#include "rt_conveyor.h"
#endif
#if BH_RT_HAS_ENERGY
#include "rt_energy.h"
#endif
#include <stdbool.h>
#include <stddef.h>

/* Programs that run together with the supervisor */
#define WORKERS 3U
/* More than the memory for programs, a CSpace or the endpoint table could hold if ended
 * programs kept anything. */
#define RESTARTS 80U
#define REPORT_TICKS 500U
#define END_POLLS 100U
/* A visit to a CPU lasts until the program has reported this often. That is enough work
 * for several timer ticks, however long the program has to wait for the CPU. The first
 * report can still come from the CPU before. */
#define VISIT_REPORTS 20U
#define VISIT_TICKS 5000U
/* Between two rounds when all checks are done */
#if BH_RT_HAS_CONVEYOR
#define IDLE_TICKS 5U
#elif BH_RT_HAS_WATCHDOG
#define IDLE_TICKS (RT_WATCHDOG_TIMEOUT_MS / 4U)
#else
#define IDLE_TICKS 1000U
#endif
/* On an MPU build, more than the RAM for programs could hold if any memory stayed behind */
#define MEMORY_ROUNDS 20U

static uint32_t g_bootstrap_cap;
static uint32_t g_self_process_cap;
static uint32_t g_home_cpu;

static size_t rt_strlen(const char *s) {
    size_t len = 0;
    while (s && s[len]) len++;
    return len;
}

void rt_log(const char *msg) {
    bharat_syscall(SYSCALL_WRITE, 1, (uintptr_t)msg, rt_strlen(msg), 0, 0, 0);
}

void rt_log_number(char *text, uint32_t number) {
    static const char zeros[] = "0000";
    for (char *at = text; *at != 0; ++at) {
        uint32_t found = 0;
        while (found < 4U && at[found] == zeros[found]) ++found;
        if (found < 4U) continue;
        for (uint32_t i = 4U, rest = number > 9999U ? 9999U : number; i > 0U; --i, rest /= 10U)
            at[i - 1U] = (char)('0' + rest % 10U);
        break;
    }
    rt_log(text);
}

uint64_t rt_now_ns(void) {
    uint64_t now = 0;
    (void)bh_syscall(SYSCALL_TIME_GET, 1, (long)(uintptr_t)&now, 0, 0, 0, 0);
    return now;
}

uint32_t rt_ns_to_ms(uint64_t ns) { return ns > UINT32_MAX ? 4294U : (uint32_t)ns / 1000000U; }

void rt_sleep(uint32_t ticks) { (void)bh_syscall(SYSCALL_SCHED_SLEEP, (long)ticks, 0, 0, 0, 0, 0); }

static __attribute__((noreturn)) void rt_fail(const char *msg, long status) {
    rt_log(msg);
    bharat_syscall(SYSCALL_THREAD_EXIT, status, 0, 0, 0, 0, 0);
    while (1) {}
}

static long rt_invoke(uint32_t cap, uint32_t opcode, const void *arg0, void *arg1) {
    bharat_sys_cap_invoke_args_t args = {
        .cap_id = cap,
        .opcode = opcode,
        .arg0 = (uintptr_t)arg0,
        .arg1 = (uintptr_t)arg1,
    };
    return bh_syscall(SYSCALL_CAPABILITY_INVOKE, (long)(uintptr_t)&args, 0, 0, 0, 0, 0);
}

long rt_bootstrap(uint32_t opcode, uintptr_t arg0, void *arg1) {
    return rt_invoke(g_bootstrap_cap, opcode, (const void *)arg0, arg1);
}

uint32_t rt_self_process_cap(void) { return g_self_process_cap; }

uint32_t rt_home_cpu(void) { return g_home_cpu; }

bool rt_admit(const rt_program_t *program, uint32_t priority, uint32_t budget_us, uint32_t period_us) {
#if BH_BUDGET_REQUIRED
    const bh_process_budget_t request = {.version = BH_PROCESS_BUDGET_ABI_VERSION,
        .struct_size = sizeof(request), .cpu = g_home_cpu, .budget_us = budget_us, .period_us = period_us};
    return rt_invoke(program->process_cap, BH_PROCESS_OP_SET_BUDGET, &request, NULL) == 0 &&
           rt_invoke(program->process_cap, BH_PROCESS_OP_PLACE, (const void *)(uintptr_t)(1UL << g_home_cpu),
                     (void *)(uintptr_t)priority) == 0;
#else
    (void)program; (void)priority; (void)budget_us; (void)period_us;
    return true;
#endif
}

bool rt_launch_module(const char *module, uint32_t id, bool can_launch, uint32_t on_cpu, rt_program_t *out) {
    bh_bootstrap_launch_request_t request = {
        .version = BH_BOOTSTRAP_SERVICE_ABI,
        .service_id = id,
        .delegate_launch = can_launch,
    };
    bh_bootstrap_launch_result_t result = {0};
    for (size_t i = 0; module[i] != 0; ++i) request.module_name[i] = module[i];
    if (rt_invoke(g_bootstrap_cap, BH_BOOTSTRAP_OP_LAUNCH | on_cpu, &request, &result) != 0) return false;
    *out = (rt_program_t){.process_id = result.process_id,
                          .process_cap = result.process_cap,
                          .event_cap = result.event_receive_cap,
                          .send_cap = result.service_send_cap};
    return true;
}

bool rt_launch(uint32_t role, uint32_t on_cpu, rt_program_t *out) {
    return rt_launch_module(role == BH_RT_TASK_ROLE_LIBC ? BH_RT_LIBC_MODULE : BH_RT_TASK_MODULE, role,
                            role == BH_RT_TASK_ROLE_GREEDY ||   /* it starts programs itself */
                                role == BH_RT_TASK_ROLE_SILENT, /* it tries what that allows */
                            on_cpu, out);
}

bool rt_report_status(const rt_program_t *program, uint64_t ticks, uint32_t *out_type, int32_t *out_status) {
    bh_bootstrap_service_event_t event = {0};
    uint32_t len = 0;
    if (ipc_endpoint_receive(program->event_cap, &event, sizeof(event), &len, ticks, NULL) != 0 ||
        len != sizeof(event) || event.version != BH_BOOTSTRAP_SERVICE_ABI) {
        return false;
    }
    *out_type = event.type;
    *out_status = event.status;
    return true;
}

bool rt_report(const rt_program_t *program, uint64_t ticks, uint32_t *out_type) {
    int32_t status = 0;
    return rt_report_status(program, ticks, out_type, &status);
}

static bool rt_start(uint32_t role, uint32_t expected, rt_program_t *out) {
    uint32_t type = 0;
    return rt_launch(role, 0U, out) && rt_report(out, REPORT_TICKS, &type) && type == expected;
}

bool rt_is_running(const rt_program_t *program) {
    bh_process_image_result_t info;
    return rt_invoke(program->process_cap, BH_PROCESS_OP_QUERY, NULL, &info) == 0;
}

bool rt_kill(const rt_program_t *program) {
    return rt_invoke(program->process_cap, BH_PROCESS_OP_TERMINATE, NULL, NULL) == 0;
}

bool rt_end(const rt_program_t *program) {
    /* Closed first: what a program on another CPU shared ends with the program */
    if (ipc_endpoint_close(program->send_cap) != 0 ||
        rt_invoke(program->process_cap, BH_PROCESS_OP_TERMINATE, NULL, NULL) != 0) return false;
    for (uint32_t i = 0; i < END_POLLS; ++i) {
        if (rt_invoke(program->process_cap, BH_PROCESS_OP_REAP, NULL, NULL) == 0) {
            return ipc_endpoint_close(program->event_cap) == 0;
        }
        bharat_syscall(SYSCALL_SCHED_SLEEP, 1, 0, 0, 0, 0, 0);
    }
    return false;
}

/* The kernel must end a program that reads outside its own memory. */
static bool rt_intruder_is_stopped(void) {
    rt_program_t intruder;
    uint32_t type = 0;
    if (!rt_start(BH_RT_TASK_ROLE_INTRUDER, BH_BOOTSTRAP_EVENT_BOUND, &intruder)) return false;
    for (uint32_t i = 0; i < END_POLLS; ++i) {
        if (!rt_is_running(&intruder)) {
            return !rt_report(&intruder, 0, &type) && rt_end(&intruder);
        }
        bharat_syscall(SYSCALL_SCHED_SLEEP, 1, 0, 0, 0, 0, 0);
    }
    return false;
}

/* Waits until the program has made progress; false if it stopped or lost its data. */
static bool rt_progress(const rt_program_t *program) {
    uint32_t type = BH_BOOTSTRAP_EVENT_READY;
    while (rt_report(program, 0, &type)) {
        if (type != BH_BOOTSTRAP_EVENT_READY) return false;
    }
    for (uint32_t i = 0; i < VISIT_REPORTS; ++i) {
        if (!rt_report(program, VISIT_TICKS, &type) || type != BH_BOOTSTRAP_EVENT_READY) return false;
    }
    return true;
}

/* One program computes on each CPU but its home in turn, and is ended while it is away from home. */
static bool rt_visit_all_cpus(uint64_t online, uint32_t home) {
    rt_program_t program;
    if (!rt_start(BH_RT_TASK_ROLE_COMPUTE, BH_BOOTSTRAP_EVENT_READY, &program)) return false;
    for (uint32_t cpu = 0; cpu < 32U; ++cpu) {
        if ((online & (1ULL << cpu)) == 0U || cpu == home) continue;
        if (rt_invoke(program.process_cap, BH_PROCESS_OP_PLACE, (const void *)(uintptr_t)(1U << cpu),
                      (void *)(uintptr_t)BH_PROGRAM_PRIORITY) != 0 ||
            !rt_progress(&program)) {
            return false;
        }
    }
    return rt_end(&program);
}

/* Runs a program on each other CPU that is also its home, so that its system calls and
 * its messages to the supervisor are made there. */
static bool rt_live_on_all_cpus(uint64_t online, uint32_t home) {
    for (uint32_t cpu = 0; cpu < 32U; ++cpu) {
        if ((online & (1ULL << cpu)) == 0U || cpu == home) continue;
        rt_program_t program;
        bh_process_image_result_t info = {0};
        if (!rt_launch(BH_RT_TASK_ROLE_COMPUTE, BH_BOOTSTRAP_ON_CPU(cpu), &program) ||
            rt_invoke(program.process_cap, BH_PROCESS_OP_PLACE, (const void *)(uintptr_t)(1U << cpu),
                      (void *)(uintptr_t)BH_PROGRAM_PRIORITY) != 0 ||
            rt_invoke(program.process_cap, BH_PROCESS_OP_QUERY, NULL, &info) != 0 ||
            bh_process_image_home_cpu(&info) != cpu || !rt_progress(&program) || !rt_end(&program)) {
            return false;
        }
    }
    return true;
}

static void rt_log_step(int32_t step) {
    char text[] = "RT_SUPERVISOR_ERROR: memory step 000\n";
    char *digits = &text[sizeof(text) - 5U];
    for (uint32_t i = 3U; i > 0U; --i, step /= 10) digits[i - 1U] = (char)('0' + step % 10);
    rt_log(text);
}

/* The nth CPU that runs programs, counted around */
static uint32_t rt_nth_cpu(uint64_t online, uint32_t n) {
    uint32_t cpu = 0;
    for (;; cpu = (cpu + 1U) % 32U) {
        if ((online & (1ULL << cpu)) != 0U && n-- == 0U) return cpu;
    }
}

/* Runs one side of a memory check here and the other as a program on each CPU in turn. */
static bool rt_check_memory(const bharat_bootstrap_info_t *boot, uint32_t role,
                            int32_t (*run_parent)(const bh_share_parent_t *)) {
    for (uint32_t round = 0; round < MEMORY_ROUNDS; ++round) {
        const uint32_t cpu = rt_nth_cpu(boot->online_core_mask, round);
        rt_program_t program;
        if (!rt_launch(role, BH_BOOTSTRAP_ON_CPU(cpu), &program)) return false;
        const bh_share_parent_t parent = {.self_process_cap = (uint32_t)boot->self_process_cap,
            .process_cap = program.process_cap, .event_cap = program.event_cap,
            .send_cap = program.send_cap, .online = boot->online_core_mask, .child_home = cpu};
        const int32_t step = run_parent(&parent);
        if (step != 0) {
            bh_bootstrap_service_event_t event = {0};
            uint32_t length = 0;
            rt_log_step(step);
            if (ipc_endpoint_receive(program.event_cap, &event, sizeof(event), &length, 0, NULL) == 0)
                bh_share_child_failed_step = event.status;
            if (bh_share_child_failed_step != 0) rt_log_step(bh_share_child_failed_step);
            return false;
        }
        if (!rt_end(&program)) return false;
    }
    return true;
}

#if BH_RT_KEEPS_SYSTEM_TIME || BH_RT_KEEPS_LOCK_TIME
_Static_assert(BH_KEPT_PERIOD_US == BH_BUDGET_PERIOD_US, "the checks compare the two");

static bool rt_cpu_runs_tasks(uint32_t cpu) {
    bh_system_info_t info = {0};
    return bh_shared_invoke(g_bootstrap_cap, BH_BOOTSTRAP_OP_QUERY_SYSTEM, (const void *)(uintptr_t)cpu,
                            &info) == 0 && (bh_system_info_cpu_runs(&info) & BH_CPU_RUNS_TASK) != 0U;
}

/* What the product keeps on a CPU. The last number is for all others too. */
#define RT_OF_CPU(list, cpu) ((list)[(cpu) < sizeof(list) / sizeof((list)[0]) ? (cpu) : sizeof(list) / sizeof((list)[0]) - 1U])
static const uint32_t g_system_us[] = {BH_SYSTEM_BUDGETS_US};
static const uint32_t g_lock_us[] = {BH_LOCK_BUDGETS_US};

static uint32_t rt_kept_us(uint32_t cpu) { return RT_OF_CPU(g_system_us, cpu) + RT_OF_CPU(g_lock_us, cpu); }

static bool rt_launch_for_check(uint32_t role, uint32_t cpu, bh_share_parent_t *out) {
    rt_program_t program;
    if (!rt_launch(role, BH_BOOTSTRAP_ON_CPU(cpu), &program)) return false;
    *out = (bh_share_parent_t){.self_process_cap = g_self_process_cap,
        .process_cap = program.process_cap, .event_cap = program.event_cap,
        .send_cap = program.send_cap, .child_home = cpu};
    return true;
}

static bool rt_end_after_check(const bh_share_parent_t *parent) {
    const rt_program_t program = {.process_cap = parent->process_cap,
        .event_cap = parent->event_cap, .send_cap = parent->send_cap};
    return rt_end(&program);
}
#endif

/* Runs a check with two programs on each other CPU, or on the only one, twice: what a program was
 * given is there again after its end. The second time the programs may have another home. */
static bool rt_check_pairs(const bharat_bootstrap_info_t *boot, const uint32_t roles[2], bool other_home,
                           int32_t (*run_parent)(const bh_share_parent_t *, const bh_share_parent_t *)) {
    const uint64_t others = boot->online_core_mask & ~(1ULL << boot->home_core_id);
    const uint64_t cpus = others != 0U ? others : boot->online_core_mask;
    for (uint32_t i = 0; i < 64U; ++i) {
        const uint32_t cpu = i % 32U;
        if ((cpus & (1ULL << cpu)) == 0U) continue;
        rt_program_t programs[2];
        bh_share_parent_t parents[2];
        for (uint32_t k = 0; k < 2U; ++k) {
            const uint32_t home = i < 32U || !other_home ? cpu : boot->home_core_id;
            if (!rt_launch(roles[k], BH_BOOTSTRAP_ON_CPU(home), &programs[k])) return false;
            parents[k] = (bh_share_parent_t){.self_process_cap = g_self_process_cap,
                .process_cap = programs[k].process_cap, .event_cap = programs[k].event_cap,
                .send_cap = programs[k].send_cap, .child_home = cpu,
                .other_home = home != cpu ? 1U << home : 0U};
        }
        const int32_t step = run_parent(&parents[0], &parents[1]);
        if (step != 0) {
            rt_log_step(step);
            return false;
        }
        if (!rt_end(&programs[0]) || !rt_end(&programs[1])) return false;
    }
    return true;
}

#if defined(BHARAT_RESPONSE_BENCHMARK)
static bool rt_launch_response(uint32_t cpu, bh_share_parent_t *out) {
    rt_program_t program;
    if (!rt_launch(BH_RT_TASK_ROLE_RESPONSE, BH_BOOTSTRAP_ON_CPU(cpu), &program)) return false;
    *out = (bh_share_parent_t){.self_process_cap = g_self_process_cap,
        .process_cap = program.process_cap, .event_cap = program.event_cap,
        .send_cap = program.send_cap, .child_home = cpu};
    return true;
}

static bool rt_end_response(const bh_share_parent_t *parent) {
    const rt_program_t program = {.process_cap = parent->process_cap,
        .event_cap = parent->event_cap, .send_cap = parent->send_cap};
    return rt_end(&program);
}
#endif

#if BH_RT_KEEPS_SYSTEM_TIME
/* On each CPU for real-time programs, twice: what a program was given is there again after its end */
static bool rt_check_system_time(const bharat_bootstrap_info_t *boot) {
    for (uint32_t i = 0; i < 64U; ++i) {
        const uint32_t cpu = i % 32U;
        if ((boot->online_core_mask & (1ULL << cpu)) == 0U || !rt_cpu_runs_tasks(cpu)) continue;
        bh_share_parent_t parent;
        if (!rt_launch_for_check(BH_RT_TASK_ROLE_RUNAWAY, cpu, &parent)) return false;
        const int32_t step = bh_system_time_run_parent(&parent, rt_kept_us(cpu), cpu == boot->home_core_id);
        if (step != 0) {
            rt_log_step(step);
            return false;
        }
        if (!rt_end_after_check(&parent)) return false;
    }
    return true;
}
#endif

#if BH_RT_KEEPS_LOCK_TIME
/* On each CPU for real-time programs that keeps time for locks. The thread that waits is on the next
 * CPU for such programs, or on the same one if there is no other. */
static bool rt_check_lock_time(const bharat_bootstrap_info_t *boot) {
    uint32_t cpus = 0U;
    for (uint32_t cpu = 0; cpu < 32U; ++cpu) {
        if ((boot->online_core_mask & (1ULL << cpu)) != 0U && rt_cpu_runs_tasks(cpu)) cpus |= 1U << cpu;
    }
    for (uint32_t cpu = 0; cpu < 32U; ++cpu) {
        if ((cpus & (1U << cpu)) == 0U || RT_OF_CPU(g_lock_us, cpu) == 0U) continue;
        uint32_t other = (cpu + 1U) % 32U;
        while ((cpus & (1U << other)) == 0U) other = (other + 1U) % 32U;
        bh_share_parent_t locks, runs;
        if (!rt_launch_for_check(BH_RT_TASK_ROLE_LOCK, other, &locks) ||
            !rt_launch_for_check(BH_RT_TASK_ROLE_RUNAWAY, cpu, &runs)) return false;
        const int32_t step = bh_lock_time_run_parent(&locks, &runs, rt_kept_us(cpu));
        if (step != 0) {
            rt_log_step(step);
            if (bh_share_child_failed_step != 0) rt_log_step(bh_share_child_failed_step);
            return false;
        }
        if (!rt_end_after_check(&locks) || !rt_end_after_check(&runs)) return false;
    }
    return true;
}
#endif

static void rt_run_programs(const bharat_bootstrap_info_t *boot) {
    rt_program_t workers[WORKERS];
    uint32_t type = 0;
    for (uint32_t i = 0; i < WORKERS; ++i) {
        if (!rt_start(BH_RT_TASK_ROLE_WORKER, BH_BOOTSTRAP_EVENT_READY, &workers[i])) {
            rt_fail("RT_SUPERVISOR_ERROR: program did not start\n", 4);
        }
    }
    rt_log("RT_PROGRAMS: RUNNING\n");

    if (!rt_intruder_is_stopped()) {
        rt_fail("RT_SUPERVISOR_ERROR: program left its memory\n", 5);
    }
    rt_log("RT_PROGRAMS: ISOLATED\n");

    for (uint32_t i = 0; i < RESTARTS; ++i) {
        rt_program_t *worker = &workers[i % WORKERS];
        if (!rt_end(worker) ||
            !rt_start(BH_RT_TASK_ROLE_WORKER, BH_BOOTSTRAP_EVENT_READY, worker)) {
            rt_fail("RT_SUPERVISOR_ERROR: program did not restart\n", 6);
        }
    }
    for (uint32_t i = 0; i < WORKERS; ++i) {
        if (rt_report(&workers[i], 0, &type)) {
            rt_fail("RT_SUPERVISOR_ERROR: program lost its data\n", 7);
        }
    }
    rt_log("RT_PROGRAMS: RESTARTED\n");

    if ((boot->online_core_mask & (boot->online_core_mask - 1U)) != 0U) {
        if (!rt_visit_all_cpus(boot->online_core_mask, boot->home_core_id)) {
            rt_fail("RT_SUPERVISOR_ERROR: program did not run on every CPU\n", 8);
        }
        rt_log("RT_PROGRAMS: ON_ALL_CPUS\n");
        if (!rt_live_on_all_cpus(boot->online_core_mask, boot->home_core_id)) {
            rt_fail("RT_SUPERVISOR_ERROR: program did not live on every CPU\n", 9);
        }
        rt_log("RT_PROGRAMS: AT_HOME_ON_ALL_CPUS\n");
    }

    if (!rt_check_memory(boot, BH_RT_TASK_ROLE_SHARE, bh_share_run_parent)) {
        rt_fail("RT_SUPERVISOR_ERROR: memory was not shared or not taken back\n", 10);
    }
    rt_log("RT_PROGRAMS: SHARED_MEMORY\n");
    if (!rt_check_memory(boot, BH_RT_TASK_ROLE_GREEDY, bh_limit_run_parent)) {
        rt_fail("RT_SUPERVISOR_ERROR: program was not kept to its limits\n", 11);
    }
    rt_log("RT_PROGRAMS: MEMORY_LIMIT\n");
    if (!rt_check_memory(boot, BH_RT_TASK_ROLE_PRIVATE, bh_private_run_parent)) {
        rt_fail("RT_SUPERVISOR_ERROR: private memory did not work or was not freed\n", 12);
    }
    rt_log("RT_PROGRAMS: PRIVATE_MEMORY\n");
    if (!rt_check_memory(boot, BH_RT_TASK_ROLE_THREADS, bh_thread_run_parent)) {
        rt_fail("RT_SUPERVISOR_ERROR: threads of a program did not work or did not end\n", 13);
    }
    rt_log("RT_PROGRAMS: THREADS\n");
    const int32_t step = bh_executable_check(g_bootstrap_cap, g_self_process_cap, BH_RT_TASK_MODULE);
    if (step != 0) {
        rt_log_step(step);
        rt_fail("RT_SUPERVISOR_ERROR: executable images did not work\n", 19);
    }
    rt_log("RT_PROGRAMS: EXECUTABLES\n");
    static const uint32_t budget_roles[] = {BH_RT_TASK_ROLE_RUNAWAY, BH_RT_TASK_ROLE_PERIODIC};
    if (!rt_check_pairs(boot, budget_roles, true, bh_budget_run_parent)) {
        rt_fail("RT_SUPERVISOR_ERROR: a program was not kept to its time\n", 21);
    }
    rt_log("RT_PROGRAMS: TIME_BUDGETS\n");
#if BH_RT_KEEPS_SYSTEM_TIME
    if (!rt_check_system_time(boot)) {
        rt_fail("RT_SUPERVISOR_ERROR: the system and a program did not both get their time\n", 22);
    }
    rt_log("RT_PROGRAMS: SYSTEM_TIME\n");
#endif
#if BH_RT_KEEPS_LOCK_TIME
    if (!rt_check_lock_time(boot)) {
        rt_fail("RT_SUPERVISOR_ERROR: a lock was not freed, or that took time from others\n", 23);
    }
    rt_log("RT_PROGRAMS: LOCK_TIME\n");
#endif
#if BH_RT_HAS_RESERVED_OBJECTS
    static const uint32_t reserve_roles[] = {BH_RT_TASK_ROLE_CAPABILITIES, BH_RT_TASK_ROLE_CAPABILITIES};
    if (!rt_check_pairs(boot, reserve_roles, false, bh_reserved_run_parent)) {
        rt_fail("RT_SUPERVISOR_ERROR: a program lost what was reserved for it\n", 20);
    }
    rt_log("RT_PROGRAMS: RESERVED_OBJECTS\n");
#endif
#if BH_RT_IMAGE_HAS_LIBC_CHECK
    if (!rt_check_memory(boot, BH_RT_TASK_ROLE_LIBC, bh_libc_run_parent)) {
        rt_fail("RT_SUPERVISOR_ERROR: the C library did not work\n", 14);
    }
    rt_log("RT_PROGRAMS: LIBC\n");
#endif
#if BH_RT_HAS_WATCHDOG
    if (!rt_watchdog_arm()) rt_fail("RT_SUPERVISOR_ERROR: no working watchdog\n", 15);
#endif
#if BH_RT_HAS_SUPERVISION
    if (!rt_check_supervision()) {
        rt_fail("RT_SUPERVISOR_ERROR: failed programs were not handled as they should\n", 16);
    }
    rt_log("RT_SUPERVISION: WORKS\n");
#endif
#if BH_RT_HAS_CONVEYOR || BH_RT_HAS_ENERGY
    /* A real-time kernel has 16 endpoints for each CPU, and the machine programs need most of them */
    for (uint32_t i = 0; i < WORKERS; ++i) {
        if (!rt_end(&workers[i])) rt_fail("RT_SUPERVISOR_ERROR: program did not end\n", 18);
    }
#endif
#if BH_RT_HAS_CONVEYOR
    if (!rt_conveyor_check()) rt_fail("RT_SUPERVISOR_ERROR: the conveyor does not work\n", 17);
#endif
#if BH_RT_HAS_ENERGY
    if (!rt_energy_check()) rt_fail("RT_SUPERVISOR_ERROR: the energy monitor does not work\n", 19);
#endif
}

static void rt_verify_flash_xip(void) {
    rt_program_t xip_a = {0};
    if (!rt_launch_module("apps/xip_demo", 1001U, false, 0U, &xip_a)) {
        return; /* Flash XIP module not attached on this target; skip cleanly */
    }
    rt_program_t xip_b = {0};
    if (!rt_launch_module("apps/xip_demo", 1002U, false, 0U, &xip_b)) {
        rt_fail("RT_SUPERVISOR_ERROR: XIP second instance failed launch\n", 101);
    }

    uint32_t type_a = 0U, type_b = 0U;
    int32_t status_a = -1, status_b = -1;
    if (!rt_report_status(&xip_a, REPORT_TICKS, &type_a, &status_a) ||
        type_a != BH_BOOTSTRAP_EVENT_READY || status_a != 0) {
        rt_fail("RT_SUPERVISOR_ERROR: XIP instance A failed\n", 102);
    }
    if (!rt_report_status(&xip_b, REPORT_TICKS, &type_b, &status_b) ||
        type_b != BH_BOOTSTRAP_EVENT_READY || status_b != 0) {
        rt_fail("RT_SUPERVISOR_ERROR: XIP instance B failed\n", 103);
    }
    if (!rt_end(&xip_a) || !rt_end(&xip_b)) {
        rt_fail("RT_SUPERVISOR_ERROR: XIP instance cleanup failed\n", 104);
    }

    /* Probe unauthorized Flash write rejection (role 1009 attempts store to .rodata in Flash) */
    rt_program_t xip_fault = {0};
    if (!rt_launch_module("apps/xip_demo", 1009U, false, 0U, &xip_fault)) {
        rt_fail("RT_SUPERVISOR_ERROR: XIP fault-probe launch failed\n", 105);
    }
    uint32_t type_f = 0U;
    int32_t status_f = 0;
    if (rt_report_status(&xip_fault, REPORT_TICKS, &type_f, &status_f) &&
        type_f == BH_BOOTSTRAP_EVENT_READY) {
        rt_fail("RT_SUPERVISOR_ERROR: XIP Flash write was NOT rejected\n", 106);
    }
    (void)rt_end(&xip_fault);

    /* Launch third instance after reap to prove SRAM quota reclamation */
    rt_program_t xip_c = {0};
    uint32_t type_c = 0U;
    int32_t status_c = -1;
    if (!rt_launch_module("apps/xip_demo", 1003U, false, 0U, &xip_c) ||
        !rt_report_status(&xip_c, REPORT_TICKS, &type_c, &status_c) ||
        type_c != BH_BOOTSTRAP_EVENT_READY || status_c != 0 ||
        !rt_end(&xip_c)) {
        rt_fail("RT_SUPERVISOR_ERROR: XIP quota reuse failed\n", 107);
    }

    rt_log("RT_FLASH_XIP: PASS\n");
}

void _start(const bharat_user_startup_t *startup) {
    rt_log("RT_SUPERVISOR: ENTERED\n");

    // Perform validation of the startup contract
    if (!startup) {
        rt_fail("RT_SUPERVISOR_ERROR: Startup struct is NULL\n", 1);
    }

    if (startup->abi_version != 1 || startup->struct_size != sizeof(*startup) ||
        (startup->flags & BH_USER_STARTUP_FLAG_ROOT_LAUNCH_EXTENSION) == 0) {
        rt_fail("RT_SUPERVISOR_ERROR: Invalid ABI version or struct size\n", 2);
    }

    const bh_root_launch_info_t *launch =
        (const bh_root_launch_info_t *)((const uint8_t *)startup +
                                       startup->struct_size);
    if (launch->version != BH_ROOT_LAUNCH_ABI_VERSION ||
        launch->size != sizeof(*launch) ||
        launch->runtime_model != BH_USERSPACE_RUNTIME_STATIC) {
        rt_fail("RT_SUPERVISOR_ERROR: Invalid root launch contract\n", 3);
    }

    g_bootstrap_cap = (uint32_t)startup->bootstrap.bootstrap_cap;
    g_self_process_cap = (uint32_t)startup->bootstrap.self_process_cap;
    g_home_cpu = startup->bootstrap.home_core_id;
    rt_run_programs(&startup->bootstrap);
    rt_verify_flash_xip();

    rt_log("RT_RUNTIME: STABLE\n");
#if defined(BHARAT_RESPONSE_BENCHMARK)
    const response_parent_t response = {.self_process_cap = g_self_process_cap,
        .bootstrap_cap = g_bootstrap_cap, .online = startup->bootstrap.online_core_mask,
        .launch = rt_launch_response, .end = rt_end_response};
    response_run_parent(&response);
#endif

    /* Sleep, do not yield: this thread outranks the kernel's per-core threads,
     * so a yield loop would keep them off the boot CPU for ever. */
#if BH_RT_HAS_WATCHDOG
    bool held = false;
#endif
#if BH_RT_HAS_CONVEYOR
    bool works = true;
#endif
    for (;;) {
#if BH_RT_HAS_CONVEYOR
        if (works && !rt_conveyor_poll()) {
            works = false; /* no more kicks: the watchdog restarts the machine */
            rt_log("RT_SUPERVISOR_ERROR: the conveyor cannot be looked after\n");
        }
        if (works)
#endif
        rt_watchdog_kick();
#if BH_RT_HAS_WATCHDOG
        if (!held && rt_watchdog_has_held()) {
            held = true;
            rt_log("RT_WATCHDOG: KICKED_IN_TIME\n");
        }
#endif
        rt_sleep(IDLE_TICKS);
    }
}
