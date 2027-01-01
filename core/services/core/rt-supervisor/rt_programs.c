#include "rt_programs.h"
#include <bharat/uapi/bootstrap/rt_task.h>
#include <bharat/uapi/bootstrap/service_launch.h>
#include <bharat/uapi/syscall/bh_syscall.h>
#include <bharat/uapi/syscall_args.h>
#include <bharat/uapi/syscall_nr.h>
#include <bharat/program_priority.h>
#include <ipc_user.h>
#include <stddef.h>

#define END_POLLS 100U

static uint32_t g_bootstrap_cap;
static uint32_t g_self_process_cap;
static uint32_t g_home_cpu;
static uint32_t g_online;

void rt_programs_begin(const bharat_bootstrap_info_t *boot) {
    g_bootstrap_cap = (uint32_t)boot->bootstrap_cap;
    g_self_process_cap = (uint32_t)boot->self_process_cap;
    g_home_cpu = boot->home_core_id;
    g_online = (uint32_t)boot->online_core_mask;
}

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

long rt_invoke(uint32_t cap, uint32_t opcode, const void *arg0, void *arg1) {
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

uint32_t rt_bootstrap_cap(void) { return g_bootstrap_cap; }

uint32_t rt_self_process_cap(void) { return g_self_process_cap; }

uint32_t rt_home_cpu(void) { return g_home_cpu; }

uint32_t rt_background_cpu(void) {
    for (uint32_t i = 0; i < 32U; ++i) {
        const uint32_t cpu = (g_home_cpu + i) % 32U;
        bh_system_info_t info = {0};
        if ((g_online & (1U << cpu)) != 0U &&
            rt_bootstrap(BH_BOOTSTRAP_OP_QUERY_SYSTEM, cpu, &info) == 0 &&
            (bh_system_info_cpu_runs(&info) & BH_CPU_RUNS_BACKGROUND) != 0U) return cpu;
    }
    return g_home_cpu;
}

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

static bh_process_periods_v2_t rt_periods(const rt_program_t *program) {
    bh_process_periods_v2_t periods = {.version = BH_PROCESS_PERIODS_ABI_VERSION_2,
        .struct_size = sizeof(periods), .cpu = g_home_cpu};
    if (rt_invoke(program->process_cap, BH_PROCESS_OP_END_PERIOD, &periods, NULL) != 0)
        return (bh_process_periods_v2_t){0};
    return periods;
}

uint32_t rt_budget_used_up(const rt_program_t *program) { return rt_periods(program).budgets_used_up; }

uint32_t rt_missed_deadlines(const rt_program_t *program) { return rt_periods(program).missed_deadlines; }

uint32_t rt_loans_used_up(const rt_program_t *program) { return rt_periods(program).loans_used_up; }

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
