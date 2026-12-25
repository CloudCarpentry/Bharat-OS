#include <bharat/namesvc/client.h>
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/bootstrap/service_launch.h>
#include <bharat/uapi/init/bootstrap.h>
#include <bharat/uapi/syscall/bh_syscall.h>
#include <bharat/uapi/syscall_args.h>
#include <bharat/uapi/vm_manager/contract.h>
#include <compute_check.h>
#include <stdbool.h>
#include <stddef.h>

/*
 * Benchmark builds only. Measures system calls and IPC of a program whose home CPU is the
 * one that init launched it on. "away" means that it computes on another CPU, so that
 * every system call that uses something of its home first takes it there. Reading the clock is a system call itself, so
 * operations are measured in batches.
 */
#define BATCHES 21U
#define MAX_LINE 128U

static uint64_t g_samples[BATCHES];

typedef bool (*bench_step_t)(void);

static bool nop(void) { return bharat_syscall(BH_SYS_NOP, 0, 0, 0, 0, 0, 0) == 0; }

static bool read_clock(void) {
    uint64_t now = 0;
    return bharat_runtime_now_ns(&now) == 0;
}

/* The home CPU refuses it, because there is no such capability. */
static bool use_capability(void) { return bharat_syscall(BH_SYS_THREAD_DESTROY, 0, 0, 0, 0, 0, 0) != 0; }

static bool compute(void) {
    static uint64_t first;
    const uint64_t sum = bh_compute_checksum();
    if (first == 0U) first = sum;
    return sum == first;
}

/* A request to namesvc and its reply */
static bool ask(void) {
    bharat_service_id_t id;
    bharat_ipc_endpoint_t endpoint;
    uint32_t version;
    return namesvc_lookup("no.such.service", &id, &endpoint, &version) != 0;
}

/* The same with a capability in the reply */
static bool look_up(void) {
    bharat_service_id_t id;
    bharat_ipc_endpoint_t endpoint;
    uint32_t version;
    return namesvc_lookup(VM_MANAGER_SERVICE_NAME, &id, &endpoint, &version) == 0 &&
           bharat_ipc_endpoint_close(endpoint) == 0;
}

static size_t put_text(char *line, size_t n, const char *text) {
    while (*text != '\0') line[n++] = *text++;
    return n;
}

static size_t put_number(char *line, size_t n, uint64_t value) {
    char digits[20];
    uint32_t used = 0U;
    do {
        digits[used++] = (char)('0' + value % 10U);
        value /= 10U;
    } while (value != 0U);
    line[n++] = ' ';
    while (used != 0U) line[n++] = digits[--used];
    return n;
}

static bool measure(const char *name, uint32_t home, bench_step_t step, uint32_t batch) {
    for (uint32_t i = 0; i < BATCHES; ++i) {
        uint64_t begin = 0;
        uint64_t end = 0;
        if (bharat_runtime_now_ns(&begin) != 0) return false;
        for (uint32_t k = 0; k < batch; ++k) {
            if (!step()) {
                bharat_runtime_log("SMP_BENCH: NOT_MEASURED ");
                bharat_runtime_log(name);
                bharat_runtime_log("\n");
                return false;
            }
        }
        if (bharat_runtime_now_ns(&end) != 0) return false;
        const uint64_t value = (end - begin) / batch;
        uint32_t at = i;
        for (; at != 0U && g_samples[at - 1U] > value; --at) g_samples[at] = g_samples[at - 1U];
        g_samples[at] = value;
    }
    char line[MAX_LINE];
    size_t n = put_text(line, 0U, "SMP_BENCH: program_on_cpu");
    line[n++] = (char)('0' + home);
    line[n++] = '.';
    n = put_text(line, n, name);
    n = put_number(line, n, g_samples[0]);
    n = put_number(line, n, g_samples[BATCHES / 2U]);
    n = put_number(line, n, g_samples[BATCHES - 1U]);
    line[n++] = '\n';
    line[n] = '\0';
    bharat_runtime_log(line);
    return true;
}

static bool compute_on(uint32_t cpu) {
    bharat_sys_cap_invoke_args_t args = {
        .cap_id = (uint32_t)bharat_runtime_get_startup()->bootstrap.self_process_cap,
        .opcode = BH_PROCESS_OP_PLACE, .arg0 = 1U << cpu, .arg1 = 0U};
    return bharat_syscall(BH_SYS_CAPABILITY_INVOKE, (uintptr_t)&args, 0, 0, 0, 0, 0) == 0;
}

int32_t run_benchmark(void);

/* Returns 0, or the step that failed. */
int32_t run_benchmark(void) {
    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    const uint32_t online = (uint32_t)startup->bootstrap.online_core_mask;
    const uint32_t home = startup->bootstrap.home_core_id;
    const uint32_t away = home == 0U ? 1U : 0U;

    if (!compute_on(home)) return 20;
    if (!measure("compute.at_home", home, compute, 40U)) return 21;
    if (!measure("syscall.at_home", home, nop, 200U)) return 22;
    if (!measure("clock.at_home", home, read_clock, 200U)) return 31;
    if (!measure("capability_call.at_home", home, use_capability, 200U)) return 32;
    if (!measure("ipc_round_trip.at_home", home, ask, 20U)) return 23;
    if (!measure("ipc_with_capability.at_home", home, look_up, 20U)) return 24;
    if ((online & (1U << away)) != 0U) {
        if (!compute_on(away)) return 25;
        if (!measure("compute.away", home, compute, 40U)) return 26;
        if (!measure("syscall.away", home, nop, 200U)) return 27;
        if (!measure("clock.away", home, read_clock, 200U)) return 33;
        if (!measure("capability_call.away", home, use_capability, 50U)) return 34;
        if (!measure("ipc_round_trip.away", home, ask, 20U)) return 28;
        if (!compute_on(home)) return 29;
    }
    return bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_READY, 0) == 0 ? 0 : 30;
}
