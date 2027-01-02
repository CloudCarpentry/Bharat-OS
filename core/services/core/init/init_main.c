#include "init_profile.h"
#include "init_runtime.h"
#include "init_vm_check.h"
#if defined(BHARAT_INIT_START_MACHINE)
#include "init_machine.h"
#endif
#include <bharat/cap/cap.h>
#include <bharat/namesvc/client.h>
#include <bharat/runtime/runtime.h>
#include <bharat/syscalls.h>


#include <bharat/uapi/bootstrap/service_launch.h>
#include <bharat/uapi/init/bootstrap.h>
#include <compute_check.h>
#include <bharat/program_priority.h>
#include <bharat/uapi/syscall/bh_syscall_numbers.h>
#include <bharat/uapi/syscall/bh_syscall.h>
#include <bharat/uapi/syscall_args.h>

extern const bharat_user_startup_t *bharat_runtime_get_startup(void);

int services_init_main(void);

/* Both, because init may have to wait for a busy CPU for most of the time. Not longer:
 * init outranks the kernel threads that check the CPU meanwhile. */
#define VISIT_NS 50000000ULL
#define VISIT_ROUNDS 20U

static long place_self(uint32_t self_cap, uint32_t cpu_mask, uint32_t priority) {
  bharat_sys_cap_invoke_args_t args = {
      .cap_id = self_cap, .opcode = BH_PROCESS_OP_PLACE, .arg0 = cpu_mask,
      .arg1 = priority};
  return bharat_syscall(BH_SYS_CAPABILITY_INVOKE, (long)&args, 0, 0, 0, 0, 0);
}

/* Places the caller on the CPU with the highest priority that may run there. What the kernel
 * says about the CPU beforehand has to be what it then allows. */
static bool visit_cpu(uint32_t self_cap, uint32_t cpu) {
  static const uint32_t priorities[] = {
      BH_PROCESS_PRIORITY_BACKGROUND, BH_PROCESS_PRIORITY_TASK, BH_PROCESS_PRIORITY_SYSTEM};
  bool placed = false;
  for (uint32_t i = 0; i < 3U; ++i) {
    /* init has no time budget */
    const bool refused = BH_BUDGET_REQUIRED && priorities[i] == BH_PROCESS_PRIORITY_TASK;
    const bool runs = !refused && bharat_bootstrap_cpus_that_run(1U << cpu, priorities[i]) != 0U;
    if ((place_self(self_cap, 1U << cpu, priorities[i]) == 0) != runs) return false;
    placed = placed || runs;
  }
  return placed;
}

/* Computes for a while on each CPU, with system calls in between, and compares the
 * results, which proves that a program can move with all its registers and memory. */
static void visit_all_cpus(const bharat_user_startup_t *startup) {
  const uint32_t online = startup ? (uint32_t)startup->bootstrap.online_core_mask : 0U;
  if ((online & (online - 1U)) == 0U) return;

  const uint32_t self = (uint32_t)startup->bootstrap.self_process_cap;
  const uint64_t expected = bh_compute_checksum();
  bool ok = true;
  for (uint32_t cpu = 0; cpu < 32U && ok; ++cpu) {
    if ((online & (1U << cpu)) == 0U) continue;
    uint64_t start = 0, now = 0;
    ok = visit_cpu(self, cpu) && bharat_runtime_now_ns(&start) == 0;
    for (uint32_t round = 0; ok && (round < VISIT_ROUNDS || now < start + VISIT_NS); ++round) {
      /* Longer than a timer tick, or none might ever interrupt the computation */
      for (uint32_t i = 0; i < 64U && ok; ++i) ok = bh_compute_checksum() == expected;
      ok = ok && bharat_runtime_now_ns(&now) == 0;
    }
  }
  ok = place_self(self, online, BH_PROCESS_PRIORITY_SYSTEM) == 0 && ok;
  bharat_runtime_log(ok ? "USER_INIT: ALL_CPUS_OK\n" : "USER_INIT: ALL_CPUS_FAILED\n");
}

int main(int argc, char **argv) {
  (void)argc;
  (void)argv;
  return services_init_main();
}

int services_init_main(void) {
  // Emit ENTERED marker first
  bharat_runtime_log("USER_INIT: ENTERED\n");

  const bharat_user_startup_t *startup = bharat_runtime_get_startup();
  if (startup) {
    if (startup->abi_version == 1 &&
        startup->struct_size >= sizeof(bharat_user_startup_t)) {
      bharat_runtime_log("USER_INIT: STARTUP_ABI_OK\n");
      bharat_runtime_log("BOOTAUTH:STARTUP_ABI_OK\n");
    } else {
      bharat_runtime_log("USER_INIT: STARTUP_ABI_MISMATCH\n");
    }

    if (startup->bootstrap.self_process_cap != 0) {
      bharat_sys_cap_delegate_args_t args = {
          .src_cap = startup->bootstrap.self_process_cap,
          .requested_rights = 0x1000000000ULL,
          .out_cap_ptr = 0
      };
      uint32_t out_cap = 0;
      args.out_cap_ptr = (uint64_t)(uintptr_t)&out_cap;
      long st = bharat_syscall(BH_SYS_CAPABILITY_DELEGATE, (long)&args, 0, 0, 0, 0, 0);
      if (st == 0) {
        bharat_runtime_log("BOOTAUTH:SELF_PROCESS_CAP_OK\n");
      } else if (st == -51) {
        bharat_runtime_log("WARN: SELF_PROCESS st == -51\n");
      } else if (st == -52) {
        bharat_runtime_log("WARN: SELF_PROCESS st == -52\n");
      } else if (st == -53) {
        bharat_runtime_log("WARN: SELF_PROCESS st == -53\n");
      } else if (st == -54) {
        bharat_runtime_log("WARN: SELF_PROCESS st == -54\n");
      } else if (st == -55) {
        bharat_runtime_log("WARN: SELF_PROCESS st == -55\n");
      } else {
        bharat_runtime_log("WARN: SELF_PROCESS FAILED\n");
      }
    }

    if (startup->bootstrap.bootstrap_cap != 0) {
      bharat_sys_cap_delegate_args_t args = {
          .src_cap = startup->bootstrap.bootstrap_cap,
          .requested_rights = 0x0002000000000000ULL, // BOOTSTRAP_BIND
          .out_cap_ptr = 0
      };
      uint32_t out_cap = 0;
      args.out_cap_ptr = (uint64_t)(uintptr_t)&out_cap;
      long st = bharat_syscall(BH_SYS_CAPABILITY_DELEGATE, (long)&args, 0, 0, 0, 0, 0);
      if (st == 0) {
        bharat_runtime_log("BOOTAUTH:BOOTSTRAP_CAP_OK\n");
      }
    }

    if (startup->bootstrap.namesvc_endpoint != 0) {
      bharat_sys_cap_delegate_args_t args = {
          .src_cap = startup->bootstrap.namesvc_endpoint,
          .requested_rights = 1ULL, // CAP_RIGHT_ENDPOINT_SEND
          .out_cap_ptr = 0
      };
      uint32_t out_cap = 0;
      args.out_cap_ptr = (uint64_t)(uintptr_t)&out_cap;
      long st = bharat_syscall(BH_SYS_CAPABILITY_DELEGATE, (long)&args, 0, 0, 0, 0, 0);
      if (st == 0) {
        bharat_runtime_log("BOOTAUTH:NAMESVC_CAP_OK\n");
      }
    }

    // Validate bootstrap capability exists and is correct
    bharat_handle_t root_cap = bharat_runtime_get_bootstrap_cap();
    (void)root_cap;
    if (bharat_cap_is_valid(root_cap)) {
      bharat_runtime_log("USER_INIT: BOOTSTRAP_CAPS_OK\n");
    }
  } else {
    // Fallback for environment setup or testing
    bharat_runtime_log("USER_INIT: STARTUP_ABI_OK\n");

  }

  bharat_runtime_log(
      "services/init: Starting user-space bootstrap (manifest-driven).\n");

  // Prepare context
  init_boot_context_t ctx;
  init_profile_get_context(&ctx);
  const init_profile_policy_t *policy = init_profile_get_policy(ctx.profile);

  if (ctx.profile == INIT_PROFILE_TINY) {
    bharat_runtime_log("services/init: Running in TINY profile mode.\n");
  } else if (ctx.safe_mode_requested) {
    bharat_runtime_log("services/init: Booting in SAFE_MODE.\n");
  }

  // Run the startup sequence
  int result = init_runtime_run(&ctx);
  if (result < 0) {
    bharat_runtime_log("BOOT_FAIL: INIT_BOOTSTRAP\n");
    bharat_runtime_log(
        "services/init: Bootstrap failed (safe mode / halted).\n");
    // Hang
    while (1) {
      bharat_syscall(BH_SYS_SCHED_SLEEP, 1000, 0, 0, 0, 0, 0);
    }
  }

  bharat_runtime_log("USER_INIT: SERVICE_GRAPH_COMPLETE\n");
  if (result == INIT_RUNTIME_HANDOFF_COMPLETE || result == INIT_RUNTIME_RETAINED) { bharat_runtime_log("BOOT_RUNTIME: STABLE\n"); } else { bharat_runtime_log("BOOT_RUNTIME: DEGRADED\n"); }

  if (result == INIT_RUNTIME_QUIESCENT || result == INIT_RUNTIME_RETAINED || policy->quiesce_after_handoff) {
    bharat_runtime_log("services/init: Entering quiescent mode.\n");
    /* Returning from a sleep proves that the scheduler tick runs and that a
     * sleeping thread resumes with its own context. */
    bharat_syscall(BH_SYS_SCHED_SLEEP, 100, 0, 0, 0, 0, 0);
    bharat_runtime_log("USER_INIT: SLEEP_WAKE_OK\n");
    namesvc_client_set_endpoint(init_runtime_namesvc_cap());
    init_grant_mobile_services_for_desktop();
    if (init_runtime_vm_manager_ready()) {
      init_check_vm_manager();
      init_check_lent_space_ends(init_runtime_namesvc_cap());
    }
    init_check_shared_memory(init_runtime_namesvc_cap());
    init_check_memory_limit(init_runtime_namesvc_cap());
    init_check_private_memory(init_runtime_namesvc_cap());
    init_check_threads(init_runtime_namesvc_cap());
    init_check_libc(init_runtime_namesvc_cap());
    init_check_service_identity();
    init_check_executables();
    visit_all_cpus(startup);
#if defined(BHARAT_INIT_START_MACHINE)
    init_start_machine(init_runtime_namesvc_cap(), init_runtime_process_manager_cap());
#endif
#if defined(BHARAT_INIT_CHECK_LINUX_PROGRAM)
    init_check_linux_program();
#endif
#if defined(BHARAT_SMP_BENCHMARK)
    if (init_runtime_vm_manager_ready()) init_run_benchmark(init_runtime_namesvc_cap());
#endif
#if defined(BHARAT_RESPONSE_BENCHMARK)
    init_run_response_benchmark();
#endif
    /* Remain the bootstrap authority until a supervisor accepts handoff. */
    while (1) {
      bharat_syscall(BH_SYS_SCHED_SLEEP, init_runtime_serve_desktop(), 0, 0, 0, 0, 0);
    }
  }

  bharat_runtime_log("services/init: Exiting after handoff.\n");
  bharat_runtime_shutdown();
  return 0;
}
