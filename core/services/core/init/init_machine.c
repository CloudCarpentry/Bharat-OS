#include "init_machine.h"
#include <stdbool.h>
#include <bharat/ipc/ipc.h>
#include <bharat/namesvc/client.h>
#include <bharat/program_priority.h>
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/bootstrap/rt_task.h>
#include <bharat/uapi/bootstrap/vm_test_client.h>
#include <bharat/uapi/process_manager/contract.h>
#include <bharat/uapi/process_manager/contract_v1.h>
#include <machine_link.h>
#include <time_budget_check.h>

#define NS_PER_MS 1000000ULL
/* In every 10 ms of its CPU: 4.5 ms for the programs of the machine, 3 ms for the load of its own
 * check, and the rest for the supervisor. More urgent than all of them. */
#define MACHINE_BUDGET_US 8800U
#define MACHINE_PRIORITY (BH_PROCESS_PRIORITY_TASK + 5U)

#define START_NS (120000U * NS_PER_MS) /* with its own check */
#define END_NS (10000U * NS_PER_MS)
#define OVERLOAD_NS (2000U * NS_PER_MS)
#define OVERLOAD_TRIES 5U
#define ROUND_TICKS 10U
/* An answer that takes longer counts as none. A caller of these services sleeps meanwhile. */
#define ANSWER_LIMIT_NS (500U * NS_PER_MS)

#define LOADS 4U
#define LINK_TICKS 1000U

static uint32_t self_cap(void) {
    return (uint32_t)bharat_runtime_get_startup()->bootstrap.self_process_cap;
}

static bool tell_machine(const bh_bootstrap_launch_result_t *machine, uint32_t kind, uint64_t value) {
    const bh_machine_link_t link = {.version = BH_MACHINE_LINK_VERSION, .kind = kind, .value = value};
    return ipc_endpoint_send(machine->service_send_cap, &link, sizeof(link), LINK_TICKS, 0, 0) == 0;
}

/* Waits for this status. Any other one counts as a failure, if it may not come before. */
static const char *hears(const bh_bootstrap_launch_result_t *machine, int32_t wanted, int32_t before,
                         uint64_t limit_ns) {
    const uint64_t start = bh_budget_now_ns();
    while (bh_budget_now_ns() - start < limit_ns) {
        bh_bootstrap_service_event_t event = {0};
        if (bharat_bootstrap_poll(machine->event_receive_cap, &event) != 0) {
            bh_share_sleep();
            continue;
        }
        if (event.type != BH_BOOTSTRAP_EVENT_READY) return "MACHINE_ENDED_BY_ITSELF";
        if (event.status == wanted) return NULL;
        if (event.status != before && event.status != BH_MACHINE_HELD_UP) return "MACHINE_SAID_SOMETHING_ELSE";
    }
    return "MACHINE_SAID_NOTHING";
}

static const char *end_program(const bh_bootstrap_launch_result_t *program) {
    if (ipc_endpoint_close(program->service_send_cap) != 0 ||
        bh_shared_invoke(program->process_cap, BH_PROCESS_OP_TERMINATE, 0, 0) != 0) return "MACHINE_TERMINATE";
    for (uint32_t tick = 0; bh_shared_invoke(program->process_cap, BH_PROCESS_OP_REAP, 0, 0) != 0; ++tick) {
        if (tick > LINK_TICKS) return "MACHINE_REAP";
        bh_share_sleep();
    }
    return ipc_endpoint_close(program->event_receive_cap) == 0 ? NULL : "MACHINE_CLOSE";
}

static const char *start_machine(uint32_t cpu, uint64_t how, bh_bootstrap_launch_result_t *machine) {
    if (bharat_bootstrap_launch("services/machine_supervisor", BH_MACHINE_ID_SUPERVISOR, 0U, 1U,
                                BH_BOOTSTRAP_ON_CPU(cpu), machine) != 0) return "MACHINE_LAUNCH";
    /* It is no trusted system program: without a budget it gets no real-time priority */
    if (bh_shared_invoke(machine->process_cap, BH_PROCESS_OP_PLACE, (const void *)(uintptr_t)(1UL << cpu),
                         (void *)(uintptr_t)MACHINE_PRIORITY) != BH_ERR_ACCESS_DENIED) return "MACHINE_NO_BUDGET";
    if (bh_budget_give(machine->process_cap, cpu, MACHINE_BUDGET_US) != 0) return "MACHINE_BUDGET";
    if (bh_shared_invoke(machine->process_cap, BH_PROCESS_OP_PLACE, (const void *)(uintptr_t)(1UL << cpu),
                         (void *)(uintptr_t)MACHINE_PRIORITY) != 0) return "MACHINE_PLACE";
    const char *failed = hears(machine, BH_MACHINE_WAITS, BH_MACHINE_WAITS, START_NS);
    if (failed) return failed;
    if (!tell_machine(machine, BH_MACHINE_LINK_START, how)) return "MACHINE_START";
    return hears(machine, BH_MACHINE_BELT_RUNS, BH_MACHINE_WAITS, START_NS);
}

static const char *end_machine(const bh_bootstrap_launch_result_t *machine) {
    if (!tell_machine(machine, BH_MACHINE_LINK_END, 0U)) return "MACHINE_END";
    const char *failed = hears(machine, BH_MACHINE_ENDED, BH_MACHINE_BELT_RUNS, END_NS);
    return failed ? failed : end_program(machine);
}

/* Two programs compute, one makes system calls and one asks the name service, all without a pause */
static const char *start_loads(uint32_t namesvc_cap, uint32_t cpu, bh_bootstrap_launch_result_t loads[LOADS]) {
    static const uint32_t roles[LOADS] = {BH_RT_TASK_ROLE_RUNAWAY, BH_RT_TASK_ROLE_RUNAWAY,
                                          BH_RT_TASK_ROLE_CALLS, BH_VM_TEST_CLIENT_LOAD_ASK};
    for (uint32_t i = 0; i < LOADS; ++i) {
        const bool asks = roles[i] == BH_VM_TEST_CLIENT_LOAD_ASK;
        if (bharat_bootstrap_launch(asks ? BH_VM_TEST_CLIENT_MODULE : BH_RT_TASK_MODULE, roles[i],
                                    asks ? namesvc_cap : 0U, 0U, BH_BOOTSTRAP_ON_CPU(cpu), &loads[i]) != 0)
            return "LOAD_LAUNCH";
        const bh_share_parent_t load = {.self_process_cap = self_cap(), .process_cap = loads[i].process_cap,
            .event_cap = loads[i].event_receive_cap, .send_cap = loads[i].service_send_cap, .child_home = cpu};
        if (!bh_share_child_says(&load, 0U)) return "LOAD_REPORT";
        /* Not on the CPU of the machine, and not in front of anybody */
        if (bh_shared_invoke(load.process_cap, BH_PROCESS_OP_PLACE, (const void *)(uintptr_t)(1UL << cpu),
                             (void *)(uintptr_t)BH_PROCESS_PRIORITY_TASK) != BH_ERR_ACCESS_DENIED)
            return "LOAD_PRIORITY";
        if (!asks && !bh_budget_start(&load, BH_PROGRAM_PRIORITY)) return "LOAD_START";
    }
    return NULL;
}

/* The name service does not know this name, and the process manager does not know this program. Both
 * have to look for it before they can say so. */
static bool services_answer(uint32_t process_manager) {
    bharat_service_id_t id = 0;
    bharat_ipc_endpoint_t endpoint = 0;
    uint32_t version = 0;
    const int found = namesvc_lookup("no.such.service", &id, &endpoint, &version);
    /* It says -1, and its interface describes -2 */
    if (found != NAMESVC_STATUS_ERR_NOTFOUND && found != -1) return false;
    const bh_pm_query_request_v1_t request = {.abi_version = BH_PM_INTERFACE_VERSION_V1,
        .struct_size = sizeof(request)};
    const bharat_ipc_msg_header_t header = {.header_version = BHARAT_IPC_HEADER_VERSION_V1,
        .service_id = PROCESS_MANAGER_SERVICE_ID, .interface_version = BH_PM_INTERFACE_VERSION_V1,
        .opcode = BH_PM_OP_QUERY_V1, .payload_size = sizeof(request)};
    bharat_ipc_msg_header_t reply_header = {0};
    bh_pm_query_response_v1_t reply = {0};
    const int32_t status = bharat_ipc_call_ex(process_manager, &header, &request, &reply_header, &reply,
                                              sizeof(reply), 1000);
    return status == BHARAT_IPC_STATUS_OK && (int32_t)reply.status == BHARAT_IPC_STATUS_ERR_NOT_FOUND;
}

static void log_ms(const char *text, uint64_t ns) {
    char number[] = "0000 ms\n";
    uint32_t ms = (uint32_t)ns / 1000000U; /* ns is at most ANSWER_LIMIT_NS */
    for (uint32_t i = 4U; i > 0U; --i, ms /= 10U) number[i - 1U] = (char)('0' + ms % 10U);
    bharat_runtime_log(text);
    bharat_runtime_log(number);
}

static const char *run_overloaded(const bh_bootstrap_launch_result_t *machine, uint32_t process_manager,
                                  uint64_t *out_answer_ns, bool *out_held_up) {
    const uint64_t start = bh_budget_now_ns();
    *out_held_up = false;
    while (bh_budget_now_ns() - start < OVERLOAD_NS) {
        const uint64_t asked = bh_budget_now_ns();
        if (!services_answer(process_manager)) return "SERVICES_NO_ANSWER";
        const uint64_t took = bh_budget_now_ns() - asked;
        if (took > *out_answer_ns) *out_answer_ns = took;
        bh_bootstrap_service_event_t event = {0};
        while (bharat_bootstrap_poll(machine->event_receive_cap, &event) == 0) {
            if (event.type != BH_BOOTSTRAP_EVENT_READY) return "MACHINE_FAILED_UNDER_LOAD";
            if (event.status == BH_MACHINE_HELD_UP) *out_held_up = true;
            else if (event.status != BH_MACHINE_BELT_RUNS) return "BELT_STOPPED_UNDER_LOAD";
        }
        (void)bh_syscall(SYSCALL_SCHED_SLEEP, ROUND_TICKS, 0, 0, 0, 0, 0);
    }
    return *out_answer_ns > ANSWER_LIMIT_NS ? "SERVICES_LATE" : NULL;
}

static const char *check_overload(uint32_t namesvc_cap, uint32_t process_manager, uint32_t load_cpu,
                                  const bh_bootstrap_launch_result_t *machine) {
    bh_bootstrap_launch_result_t loads[LOADS] = {0};
    uint64_t quiet_ns = 0, loaded_ns = 0;
    bool held_up = true;
    const char *failed = run_overloaded(machine, process_manager, &quiet_ns, &held_up);
    if (!failed) failed = start_loads(namesvc_cap, load_cpu, loads);
    /* An emulator on a busy computer can hold up the CPU of the machine. Then once more. */
    held_up = true;
    for (uint32_t tries = 0; tries < OVERLOAD_TRIES && held_up && !failed; ++tries) {
        failed = run_overloaded(machine, process_manager, &loaded_ns, &held_up);
        if (held_up) bharat_runtime_log("USER_INIT: MACHINE_WAS_HELD_UP\n");
    }
    if (!failed && held_up) failed = "MACHINE_LATE_UNDER_LOAD";
    for (uint32_t i = 0; i < LOADS && !failed; ++i) failed = end_program(&loads[i]);
    if (failed) return failed;
    log_ms("USER_INIT: SERVICES_ANSWERED without load after at most ", quiet_ns);
    log_ms("USER_INIT: SERVICES_ANSWERED under load after at most ", loaded_ns);
    return NULL;
}

void init_start_machine(uint32_t namesvc_cap, uint32_t process_manager_cap) {
    const uint32_t online = (uint32_t)bharat_runtime_get_startup()->bootstrap.online_core_mask;
    const uint32_t own = (uint32_t)bharat_runtime_get_startup()->bootstrap.home_core_id;
    const uint32_t cpus = bharat_bootstrap_cpus_that_run(online, BH_PROCESS_PRIORITY_TASK) & ~(1U << own);
    const uint32_t load_cpus = bharat_bootstrap_cpus_that_run(online, BH_PROCESS_PRIORITY_BACKGROUND);
    bh_bootstrap_launch_result_t machine = {0};
    const char *failed = cpus != 0U && load_cpus != 0U ? NULL : "MACHINE_CPUS";
    const uint32_t cpu = failed ? 0U : (uint32_t)__builtin_ctz(cpus);
    if (!failed) failed = start_machine(cpu, BH_MACHINE_START_AND_CHECK, &machine);
    if (!failed) failed = check_overload(namesvc_cap, process_manager_cap, (uint32_t)__builtin_ctz(load_cpus), &machine);
    if (!failed) bharat_runtime_log("USER_INIT: MACHINE_WITHSTANDS_LOAD\n");
    /* The whole budget is needed again, so nothing of it may be left behind */
    if (!failed) failed = end_machine(&machine);
    if (!failed) failed = start_machine(cpu, BH_MACHINE_START_ONLY, &machine);
    bharat_runtime_log(failed ? "USER_INIT: VM_CLIENT_FAILED " : "USER_INIT: MACHINE_RUNS\n");
    if (failed) {
        bharat_runtime_log(failed);
        bharat_runtime_log("\n");
    }
}
