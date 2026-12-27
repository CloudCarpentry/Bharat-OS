#include "program_bench.h"
#include "bench_report.h"
#include <bharat/uapi/bootstrap/service_launch.h>
#include <bharat/uapi/bootstrap/vm_test_client.h>
#include <bharat/uapi/syscall/bh_syscall.h>
#include <bharat/uapi/syscall_args.h>
#include <ipc_user.h>

/* Benchmark builds only. What init pays to start a program that only says that it runs, and
 * to clean up after it. */
#define PROGRAMS 21U
#define LIMIT_TICKS 5000U

static long manage(uint32_t process_cap, uint32_t operation) {
    bharat_sys_cap_invoke_args_t args = {.cap_id = process_cap, .opcode = operation};
    return bharat_syscall(BH_SYS_CAPABILITY_INVOKE, (uintptr_t)&args, 0, 0, 0, 0, 0);
}

const char *program_bench_run(uint32_t namesvc_cap, uint32_t cpu) {
    static uint64_t launched[PROGRAMS];
    static uint64_t heard[PROGRAMS];
    static uint64_t ended[PROGRAMS];
    for (uint32_t i = 0; i < PROGRAMS; ++i) {
        bh_bootstrap_launch_result_t program = {0};
        bh_bootstrap_service_event_t event = {0};
        uint32_t length = 0;
        uint64_t start = 0;
        uint64_t now = 0;
        if (bharat_runtime_now_ns(&start) != 0 ||
            bharat_bootstrap_launch(BH_VM_TEST_CLIENT_MODULE, BH_VM_TEST_CLIENT_NOTHING, namesvc_cap,
                                    0U, BH_BOOTSTRAP_ON_CPU(cpu), &program) != 0 ||
            bharat_runtime_now_ns(&now) != 0) return "BENCH_LAUNCH";
        launched[i] = now - start;
        if (ipc_endpoint_receive(program.event_receive_cap, &event, sizeof(event), &length,
                                 LIMIT_TICKS, NULL) != 0 || event.type != BH_BOOTSTRAP_EVENT_READY ||
            bharat_runtime_now_ns(&now) != 0) return "BENCH_READY";
        heard[i] = now - start;
        /* Reaping takes back what the program shared, so this comes first */
        if (ipc_endpoint_close(program.service_send_cap) != 0) return "BENCH_CLOSE";
        while (manage(program.process_cap, BH_PROCESS_OP_REAP) != 0) {
            if (bharat_runtime_now_ns(&now) != 0 || now - start > LIMIT_TICKS * 1000000ULL)
                return "BENCH_REAP";
            /* A tick is longer than what is measured here */
            (void)bharat_syscall(BH_SYS_SCHED_YIELD, 0, 0, 0, 0, 0, 0);
        }
        if (bharat_runtime_now_ns(&now) != 0) return "BENCH_CLOCK";
        ended[i] = now - start;
        if (ipc_endpoint_close(program.event_receive_cap) != 0) return "BENCH_CLOSE";
    }
    bench_report("program_start.launch_call", cpu, launched, PROGRAMS);
    bench_report("program_start.first_message", cpu, heard, PROGRAMS);
    bench_report("program_start.until_reaped", cpu, ended, PROGRAMS);
    return NULL;
}
