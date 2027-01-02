#include <bharat/namesvc/client.h>
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/bootstrap/service_launch.h>
#include <bharat/uapi/bootstrap/vm_test_client.h>
#include <bharat/uapi/capability/rights.h>
#include <bharat/uapi/init/bootstrap.h>
#include <bharat/uapi/syscall/bh_syscall.h>
#include <bharat/uapi/syscall_args.h>
#include <bharat/uapi/vm_manager/contract.h>
#include <compute_check.h>
#include <thread_user.h>
#include <ipc_user.h>
#include <stdbool.h>
#include <stddef.h>
#include "bench_report.h"
#include "parallel_bench.h"

/*
 * Benchmark builds only. Measures system calls and IPC of a program whose home CPU is the
 * one that init launched it on. "away" means that it computes on another CPU: messages are
 * sent and received there, but calls that use other capabilities first take it home.
 * Reading the clock is a system call itself, so operations are measured in batches.
 */
#define BATCHES 21U
#define SINGLES 201U
#define FULL_TABLE_MIDDLE 500U /* of the 1,020 slots that a program can have */

static uint64_t g_samples[SINGLES];

typedef bool (*bench_step_t)(void);

static bool nop(void) { return bharat_syscall(BH_SYS_NOP, 0, 0, 0, 0, 0, 0) == 0; }

static bool read_clock(void) {
    uint64_t now = 0;
    return bharat_runtime_now_ns(&now) == 0;
}

/* The home CPU refuses it, because there is no such capability. */
static bool use_capability(void) { return bharat_syscall(BH_SYS_THREAD_DESTROY, 0, 0, 0, 0, 0, 0) != 0; }

/* A message to itself: two calls that use a capability of the program */
static bool pass_message(void) {
    static uint32_t send_cap;
    static uint32_t receive_cap;
    uint32_t word = 1U;
    uint32_t length = 0U;
    if (send_cap == 0U && ipc_endpoint_create(&send_cap, &receive_cap) != 0) return false;
    return ipc_endpoint_send(send_cap, &word, sizeof(word), 0U, 0U, 0U) == 0 &&
           ipc_endpoint_receive(receive_cap, &word, sizeof(word), &length, 0U, NULL) == 0;
}

/* Two system calls: the first takes a free slot of the capability table, the second frees it */
static uint32_t g_copied_cap;

static bool take_slot(uint32_t *out_copy) {
    bharat_sys_cap_delegate_args_t args = {.src_cap = g_copied_cap,
                                           .requested_rights = BH_CAP_RIGHT_ENDPOINT_SEND,
                                           .out_cap_ptr = (uintptr_t)out_copy};
    return bharat_syscall(BH_SYS_CAPABILITY_DELEGATE, (uintptr_t)&args, 0, 0, 0, 0, 0) == 0;
}

static bool copy_capability(void) {
    uint32_t copy = 0U;
    return take_slot(&copy) && ipc_endpoint_close(copy) == 0;
}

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

/* --- Threads of this program. CPUs are masks. --- */

static uint8_t g_stack[0x3000] __attribute__((aligned(16)));
static uint32_t g_thread_cpus;
static uint32_t g_ping;
static uint32_t g_pong;

static uint32_t self_cap(void) {
    return (uint32_t)bharat_runtime_get_startup()->bootstrap.self_process_cap;
}

static void do_nothing(void *argument) { (void)argument; }

static bool start_and_join(void) {
    uint64_t id = 0;
    return bh_thread_run(self_cap(), do_nothing, NULL, g_stack, sizeof(g_stack), g_thread_cpus, 0U,
                         &id) == 0 && bh_thread_join(self_cap(), id) == 0;
}

static void wait_while(const uint32_t *word, uint32_t value) {
    while (__atomic_load_n(word, __ATOMIC_ACQUIRE) == value)
        (void)bh_thread_wait(self_cap(), word, value, BH_WAIT_FOREVER);
}

/* Answers each change of g_ping, and ends at 0 */
static void answer(void *argument) {
    uint32_t seen = 1U;
    (void)argument;
    for (;;) {
        wait_while(&g_ping, seen);
        seen = __atomic_load_n(&g_ping, __ATOMIC_ACQUIRE);
        if (seen == 0U) return;
        __atomic_store_n(&g_pong, seen, __ATOMIC_RELEASE);
        (void)bh_thread_wake(self_cap(), &g_pong, 1U);
    }
}

/* Two waits and two wake-ups between threads that share their memory */
static bool wake_and_wait(void) {
    const uint32_t before = g_ping;
    __atomic_store_n(&g_ping, before + 1U, __ATOMIC_RELEASE);
    if (bh_thread_wake(self_cap(), &g_ping, 1U) != 0) return false;
    wait_while(&g_pong, before);
    return true;
}

/* A batch hides the operation that took long. These times have one reading of the clock in them. */
static bool measure_singles(const char *name, uint32_t home, bench_step_t step) {
    for (uint32_t i = 0; i < SINGLES; ++i) {
        uint64_t begin = 0;
        uint64_t end = 0;
        if (bharat_runtime_now_ns(&begin) != 0 || !step() || bharat_runtime_now_ns(&end) != 0)
            return false;
        g_samples[i] = end - begin;
    }
    bench_report_tail(name, home, g_samples, SINGLES);
    return true;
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
        g_samples[i] = (end - begin) / batch;
    }
    bench_report(name, home, g_samples, BATCHES);
    /* What is measured alone takes too long for so many samples */
    return batch == 1U || measure_singles(name, home, step);
}

/* What a service asks about a capability that a client gave it */
static uint32_t g_held_cap;

static long compare(uint32_t presented, uint64_t right) {
    const bh_cap_same_object_t request = {.version = BH_CAP_SAME_OBJECT_VERSION,
        .struct_size = sizeof(request), .presented_cap = presented, .required_rights = right};
    const bharat_sys_cap_invoke_args_t args = {.cap_id = g_held_cap,
        .opcode = BH_CAP_OP_SAME_OBJECT, .arg0 = (uintptr_t)&request};
    return bharat_syscall(BH_SYS_CAPABILITY_INVOKE, (uintptr_t)&args, 0, 0, 0, 0, 0);
}

static bool compare_yes(void) { return compare(g_copied_cap, BH_CAP_RIGHT_ENDPOINT_SEND) == 0; }
static bool compare_no(void) { return compare(g_copied_cap, BH_CAP_RIGHT_ENDPOINT_RECEIVE) == BH_ERR_ACCESS_DENIED; }

/* With one free slot left, its handle comes back after 65,535 uses and not before, which is all that
 * 16 bits can count. Until then a handle that was closed names nothing. */
#define HANDLE_PERIOD 65535U

static bool reuse_one_slot(void) {
    uint32_t first = 0U, last = 0U;
    for (uint32_t use = 0U; use <= HANDLE_PERIOD; ++use) {
        uint32_t copy = 0U;
        if (!take_slot(&copy) || copy == 0U) return false;
        if (use == 0U) first = copy;
        if ((copy == first) != (use % HANDLE_PERIOD == 0U)) return false;
        if (compare(copy, BH_CAP_RIGHT_ENDPOINT_SEND) != 0 ||
            compare(last, BH_CAP_RIGHT_ENDPOINT_SEND) != BH_ERR_ACCESS_DENIED) return false;
        if (ipc_endpoint_close(copy) != 0) return false;
        last = copy;
    }
    bharat_runtime_log("SMP_BENCH_CHECK: one slot used 65536 times\n");
    return true;
}

/* The search for the only free slot goes through the whole table. The program ends with it full. */
static bool measure_capability_copies(uint32_t home) {
    uint32_t copy = 0U;
    uint32_t middle = 0U;
    if (ipc_endpoint_create(&g_copied_cap, &g_held_cap) != 0 ||
        !measure("capability_compare.yes", home, compare_yes, 200U) ||
        !measure("capability_compare.no", home, compare_no, 200U) ||
        !measure("capability_copy.at_home", home, copy_capability, 100U)) return false;
    for (uint32_t held = 1U; take_slot(&copy); ++held)
        if (held == FULL_TABLE_MIDDLE) middle = copy;
    return middle != 0U && ipc_endpoint_close(middle) == 0 &&
           measure("capability_copy.full_table", home, copy_capability, 100U) && reuse_one_slot();
}

static bool place(uint32_t cpus) {
    bharat_sys_cap_invoke_args_t args = {
        .cap_id = (uint32_t)bharat_runtime_get_startup()->bootstrap.self_process_cap,
        .opcode = BH_PROCESS_OP_PLACE, .arg0 = cpus, .arg1 = 0U};
    return bharat_syscall(BH_SYS_CAPABILITY_INVOKE, (uintptr_t)&args, 0, 0, 0, 0, 0) == 0;
}

static bool compute_on(uint32_t cpu) { return place(1U << cpu); }

static bool measure_threads(uint32_t home, uint32_t cpu, const char *life, const char *round_trip) {
    uint64_t id = 0;
    g_thread_cpus = 1U << cpu;
    if (!measure(life, home, start_and_join, 10U)) return false;
    g_ping = g_pong = 1U;
    if (bh_thread_run(self_cap(), answer, NULL, g_stack, sizeof(g_stack), g_thread_cpus, 0U, &id) != 0 ||
        !measure(round_trip, home, wake_and_wait, 20U)) return false;
    __atomic_store_n(&g_ping, 0U, __ATOMIC_RELEASE);
    return bh_thread_wake(self_cap(), &g_ping, 1U) == 0 && bh_thread_join(self_cap(), id) == 0;
}

/* A wake-up that finds nobody costs only the search. The other threads wait for other words. */
#define OTHERS 12U
static uint8_t g_other_stacks[OTHERS][0x1000] __attribute__((aligned(16)));
static uint32_t g_others[OTHERS];

static void wait_for_own_word(void *argument) { wait_while(argument, 0U); }

static bool wake_nobody(void) { return bh_thread_wake(self_cap(), &g_pong, 1U) == 0; }

static bool measure_wake(uint32_t home) {
    uint64_t ids[OTHERS];
    if (!measure("thread_wake.nobody", home, wake_nobody, 100U)) return false;
    for (uint32_t i = 0; i < OTHERS; ++i) {
        g_others[i] = 0U;
        if (bh_thread_run(self_cap(), wait_for_own_word, &g_others[i], g_other_stacks[i],
                          sizeof(g_other_stacks[i]), 1U << home, 0U, &ids[i]) != 0) return false;
    }
    /* All of them get to their wait */
    for (uint32_t i = 0; i < 4U; ++i) (void)bharat_syscall(BH_SYS_SCHED_SLEEP, 1, 0, 0, 0, 0, 0);
    if (!measure("thread_wake.nobody_among_12_threads", home, wake_nobody, 100U)) return false;
    for (uint32_t i = 0; i < OTHERS; ++i) {
        __atomic_store_n(&g_others[i], 1U, __ATOMIC_RELEASE);
        if (bh_thread_wake(self_cap(), &g_others[i], 1U) != 0 ||
            bh_thread_join(self_cap(), ids[i]) != 0) return false;
    }
    return true;
}

/* The same work by one thread or by several, which may run on every CPU */
static uint32_t g_threads;
static bool compute_together(void) { return bench_compute_with_threads(g_threads); }

static bool measure_parallel(uint32_t home, uint32_t online) {
    static const char *const names[BENCH_PARALLEL_MAX] = {
        "compute_together.threads_1", "compute_together.threads_2", "compute_together.threads_3",
        "compute_together.threads_4"};
    if (!place(online)) return false;
    for (g_threads = 1U; g_threads <= BENCH_PARALLEL_MAX; ++g_threads)
        if (!measure(names[g_threads - 1U], home, compute_together, 1U)) return false;
    return true;
}

/* --- Two programs that wait for each other in memory that both use --- */

#define SHARED_ADDRESS 0x68000000U
#define SHARED_LENGTH 0x1000U
#define SHARED_TICKS 5000U
#define SHARED_PING 0U /* the positions are in different cache lines */
#define SHARED_PONG 0x100U

static uint32_t g_shared_cap;
static uint8_t *g_shared;

static uint32_t *shared_word(uint32_t position) { return (uint32_t *)(void *)&g_shared[position]; }

static bool shared_begin(void) {
    const bharat_bootstrap_info_t *boot = &bharat_runtime_get_startup()->bootstrap;
    uint32_t word = 0U;
    uint32_t length = 0U;
    void *address = NULL;
    if (!compute_on(boot->home_core_id) || bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_READY, 0) != 0 ||
        ipc_endpoint_receive((uint32_t)boot->service_receive_endpoint, &word, sizeof(word), &length,
                             SHARED_TICKS, &g_shared_cap) != 0 ||
        bh_shared_map(self_cap(), g_shared_cap, SHARED_ADDRESS, SHARED_LENGTH,
                      BH_VM_PROT_READ | BH_VM_PROT_WRITE, &address) != 0) return false;
    g_shared = address;
    return true;
}

/* Changes one word and waits until the other one is no longer before */
static bool shared_tell_and_wait(uint32_t tell, uint32_t value, uint32_t wait, uint32_t before) {
    __atomic_store_n(shared_word(tell), value, __ATOMIC_RELEASE);
    if (bh_shared_wake(g_shared_cap, tell, 1U) != 0) return false;
    while (__atomic_load_n(shared_word(wait), __ATOMIC_ACQUIRE) == before) {
        const long status = bh_shared_wait(g_shared_cap, wait, before, BH_WAIT_FOREVER);
        if (status != 0 && status != BH_ERR_TRY_AGAIN) return false;
    }
    return true;
}

static int32_t shared_answer(void) {
    uint32_t seen = 0U;
    if (!shared_begin()) return 48;
    while (shared_tell_and_wait(SHARED_PONG, seen, SHARED_PING, seen)) ++seen;
    return 49;
}

static bool shared_ask(void) {
    static uint32_t before;
    ++before;
    return shared_tell_and_wait(SHARED_PING, before, SHARED_PONG, before - 1U);
}

static int32_t measure_shared(bool other_cpu) {
    const uint32_t home = bharat_runtime_get_startup()->bootstrap.home_core_id;
    if (!shared_begin()) return 50;
    if (!measure(other_cpu ? "shared_word_round_trip.other_cpu" : "shared_word_round_trip.same_cpu",
                 home, shared_ask, 20U)) return 51;
    return bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_READY, 0) == 0 ? 0 : 52;
}

/* What the other programs do meanwhile is in g_load_cases in init_vm_check.c. */
static const struct {
    const char *name;
    bench_step_t step;
    uint32_t batch;
    bool away;
} g_under_load[] = {
    {"load.ipc_round_trip.clients_1", ask, 20U, false},
    {"load.ipc_round_trip.clients_2", ask, 20U, false},
    {"load.ipc_round_trip.clients_3", ask, 20U, false},
    {"load.ipc_round_trip.clients_4", ask, 20U, false},
    {"load.ipc_round_trip.service_cpu_computes", ask, 5U, false},
    {"load.ipc_round_trip.own_cpu_computes", ask, 5U, false},
    {"load.capability_call_away.quiet", use_capability, 20U, true},
    {"load.capability_call_away.home_cpu_computes", use_capability, 5U, true},
    {"load.capability_call_away.own_cpu_computes", use_capability, 5U, true},
};

/* None of the programs has its home there except the one that shall disturb */
#define AWAY_CPU 2U

static int32_t run_under_load(uint32_t number) {
    const uint32_t home = bharat_runtime_get_startup()->bootstrap.home_core_id;
    if (number >= sizeof(g_under_load) / sizeof(g_under_load[0])) return 40;
    if (!compute_on(g_under_load[number].away ? AWAY_CPU : home)) return 41;
    if (!measure(g_under_load[number].name, home, g_under_load[number].step,
                 g_under_load[number].batch)) return 42;
    return bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_READY, 0) == 0 ? 0 : 43;
}

/* Never returns unless something fails. */
static int32_t load(bench_step_t step) {
    if (!compute_on(bharat_runtime_get_startup()->bootstrap.home_core_id) || !step()) return 44;
    if (bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_READY, 0) != 0) return 45;
    while (step()) {}
    return 46;
}

static int32_t run_quiet(void);
int32_t run_benchmark(uint32_t mode);

/* Returns 0, or the step that failed. */
int32_t run_benchmark(uint32_t mode) {
    switch (mode) {
    case BH_VM_TEST_CLIENT_BENCHMARK:
        return run_quiet();
    case BH_VM_TEST_CLIENT_LOAD_ASK:
        return load(ask);
    case BH_VM_TEST_CLIENT_LOAD_COMPUTE:
        return load(compute);
    case BH_VM_TEST_CLIENT_SHARED_ANSWER:
        return shared_answer();
    case BH_VM_TEST_CLIENT_SHARED_ASK:
    case BH_VM_TEST_CLIENT_SHARED_ASK + 1U:
        return measure_shared(mode != BH_VM_TEST_CLIENT_SHARED_ASK);
    case BH_VM_TEST_CLIENT_NOTHING:
        return bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_READY, 0) == 0 ? 0 : 47;
    default:
        return run_under_load(mode - BH_VM_TEST_CLIENT_UNDER_LOAD);
    }
}

static int32_t run_quiet(void) {
    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    const uint32_t online = (uint32_t)startup->bootstrap.online_core_mask;
    const uint32_t home = startup->bootstrap.home_core_id;
    const uint32_t away = home == 0U ? 1U : 0U;

    if (!compute_on(home)) return 20;
    if (!measure("compute.at_home", home, compute, 40U)) return 21;
    if (!measure("syscall.at_home", home, nop, 200U)) return 22;
    if (!measure("clock.at_home", home, read_clock, 200U)) return 31;
    if (!measure("capability_call.at_home", home, use_capability, 200U)) return 32;
    if (!measure("message_to_itself.at_home", home, pass_message, 100U)) return 35;
    if (!measure("ipc_round_trip.at_home", home, ask, 20U)) return 23;
    if (!measure("ipc_with_capability.at_home", home, look_up, 20U)) return 24;
    if (!measure_threads(home, home, "thread_start_and_join.same_cpu", "thread_round_trip.same_cpu"))
        return 37;
    if (!measure_wake(home)) return 43;
    if ((online & (1U << away)) != 0U) {
        if (!measure_threads(home, away, "thread_start_and_join.other_cpu",
                             "thread_round_trip.other_cpu")) return 38;
        if (!compute_on(away)) return 25;
        if (!measure("compute.away", home, compute, 40U)) return 26;
        if (!measure("syscall.away", home, nop, 200U)) return 27;
        if (!measure("clock.away", home, read_clock, 200U)) return 33;
        if (!measure("capability_call.away", home, use_capability, 50U)) return 34;
        if (!measure("message_to_itself.away", home, pass_message, 100U)) return 36;
        if (!measure("ipc_round_trip.away", home, ask, 20U)) return 28;
        if (!measure_parallel(home, online)) return 39;
        if (!compute_on(home)) return 29;
    }
    if (!measure_capability_copies(home)) return 48;
    return bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_READY, 0) == 0 ? 0 : 30;
}
