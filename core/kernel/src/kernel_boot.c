#include "boot/boot_events.h"
#include "boot/boot_args.h"
#include "hal/hal_boot.h"
#include "hal/hal_irq.h"
#include "hal/hal_timer.h"
#include "sched/ai_sched.h"
#include "sched/algo_matrix.h"
#include "core/multikernel.h"
#include "device.h"
#include "hal/hal.h"
#include "hal/hal_irq.h"
#include "hal/hal_mm.h"
#include "hal/hal_mpu.h"
#include "hal/hal_pt.h"
#include "hal/hal_tlb.h"
#include "hal/hal_discovery.h"
#include "bharat/display/display_caps.h"
#include "capability.h"
#include "hal/hal_ipi.h"
#include "ipc/mk_proto.h"
#include "ipc_async.h"
#include "kernel.h"
#include "console/console_core.h"
#include "mm.h"
#include "arch/arch_cpu_caps.h"
#include "arch/common/accel_caps_publish.h"
#include "mm_zswap.h"
#include "multicore.h"
#include "numa.h"
#include "power_thermal_perf.h"
#include "profile/profile.h"
#include "secure_boot.h"
#include <bharat/kernel/security/audit.h>
#include "security/credentials.h"
#include "security/isolation.h"
#include "profile/subsystem_profile.h"
#include "profile/execution_mode.h"
#include "trap.h"
#include "boot/boot_args.h"
#include "boot/boot_info.h"
#include "boot/boot_validate.h"
#include "boot/boot_security.h"
#include "display/boot_gui_init.h"
#include "tests/ktest.h"
#include "bharat_config.h"
#include <bharat/cpu_local.h>
#include "arch/arch_ext_state.h"
#include "arch/arch_cpu_caps.h"
#include "arch/arch_caps.h"
#include "boot/boot_mode.h"
#include "boot/boot_session.h"
#include "boot/boot_selftest.h"
#include "hal/hal_hw_caps.h"
#include "kernel/primitive.h"

#define KPRINT(s) console_write_raw(s, string_length(s))

static bool runtime_try_boot_video(const boot_info_t *boot_in);

static kstatus_t kernel_ring_doorbell(uint32_t core) {
    hal_ipi_send(core, HAL_IPI_URPC_NOTIFY);
    return K_OK;
}
static void runtime_maybe_boot_gui(bool video_mapped);

static void print_hw_caps_summary(const hal_hw_caps_t *caps) {
    if (!caps) return;

    KPRINT("  [HAL] Hardware Capability Summary:\n");
    if (caps->has_mmu) KPRINT("    - MMU: Present\n");
    if (caps->has_mpu) KPRINT("    - MPU: Present\n");
    if (caps->has_iommu) KPRINT("    - IOMMU: Present\n");
    if (caps->has_dma_coherent) KPRINT("    - DMA Coherency: Supported\n");
    if (caps->has_high_res_timer) KPRINT("    - High-Res Timer: Present\n");
    if (caps->has_atomic_64) KPRINT("    - Atomic64: Supported\n");
    if (caps->has_vector) KPRINT("    - Vector/SIMD: Present\n");
    if (caps->has_crypto_accel) KPRINT("    - Crypto Accel: Present\n");
    if (caps->has_accel_device) KPRINT("    - Accel Device: Present\n");
}

static void print_boot_diagnostics(const boot_info_t *boot) {
    if (!boot) return;

    boot_info_finalize((boot_info_t*)boot);
    KPRINT("[BOOT] BOOT_HANDOFF: NORMALIZED\n");

    boot_validation_report_t report;
    int vret = boot_validate_all((boot_info_t*)boot, &report);
    if (vret != BOOT_OK) {
        KPRINT("  [BOOT] Validation failed: ");
        if (report.message) KPRINT(report.message);
        KPRINT("\n");
        if (report.is_fatal) {
            kernel_panic("Fatal boot handoff validation error");
        }
    } else {
        KPRINT("[BOOT] BOOT_HANDOFF: VALIDATED\n");
    }

    if (boot->is_degraded) {
        KPRINT("  [BOOT] Running in degraded mode (some handoff info missing/invalid)\n");
    }

    bharat_boot_mode_t mode;
    boot_mode_resolve(boot, &mode);
    ((boot_info_t*)boot)->selected_mode = (boot_mode_t)mode; // Cast away const to set policy state
}

// External linker symbols for the subsystem registration framework
extern const subsystem_descriptor_t __start_bharat_services;
extern const subsystem_descriptor_t __stop_bharat_services;

void init_subsystems(void) {
    const subsystem_descriptor_t* current = &__start_bharat_services;

    // Default boot profile
    uint32_t active_profile_mask = 1;

    while (current < &__stop_bharat_services) {
        if ((current->profile_mask & active_profile_mask) != 0) {
            // Profile matched, start the subsystem
            if (current->init_fn) {
                current->init_fn();
            }
        }
        current++;
    }
}
const boot_info_t* g_boot_info = NULL;

void boot_common_early(const boot_info_t *boot) {
    g_boot_info = boot;

    boot_args_init(boot->cmdline);

    hal_init();

    KPRINT("\n");
    KPRINT("  ____  _                          _          ____   ____  \n");
    KPRINT(" | __ )| |__   __ _ _ __ __ _ _| |_       / ___| / ___| \n");
    KPRINT(" |  _ \\| '_ \\ / _` | '__/ _` | '__/ _` |_____| |  _  \\___ \\ \n");
    KPRINT(" | |_) | | | | (_| | | | (_| | | | (_| |_____| |_| |  ___) |\n");
    KPRINT(" |____/|_| |_|\\__,_|_|  \\__,_|_|  \\__,_|      \\____| |____/ \n");
    KPRINT("\nBharat-OS\n");

    print_boot_diagnostics(boot);

    KPRINT("  [HAL] Initialising hardware on BSP...\n");
    hal_discovery_init(boot);
    print_hw_caps_summary(hal_get_internal_hw_caps());
    KPRINT("  [HAL] Ready.\n");

    KPRINT("  [PROFILE] Applying hardware profile hooks...\n");
    profile_init();

    KernelExecutionProfile exec_profile = get_kernel_execution_profile();
    if (exec_profile == PROFILE_KERNEL_RT) {
        KPRINT("  [PROFILE] Kernel Execution Profile: RT (Real-Time)\n");
        KPRINT("BOOT_PROFILE: RT\n");
    } else if (exec_profile == PROFILE_KERNEL_MIX) {
        KPRINT("  [PROFILE] Kernel Execution Profile: MIX (Mixed RT/GP)\n");
    } else {
        KPRINT("  [PROFILE] Kernel Execution Profile: GP (General Purpose)\n");
    }


    // Print selected capabilities
    arch_caps_t arch_caps = arch_get_caps();
    if (arch_caps_test(arch_caps, ARCH_CAP_MMU_FULL)) {
        KPRINT("  [CAP] Protection Profile: MMU_FULL\n");
    } else if (arch_caps_test(arch_caps, ARCH_CAP_MMU_LITE)) {
        KPRINT("  [CAP] Protection Profile: MMU_LITE\n");
    } else if (arch_caps_test(arch_caps, ARCH_CAP_MPU_ONLY)) {
        KPRINT("  [CAP] Protection Profile: MPU_ONLY\n");
    } else {
        KPRINT("  [CAP] Protection Profile: UNKNOWN\n");
    }

    if (arch_caps_test(arch_caps, ARCH_CAP_SMP)) {
        KPRINT("  [CAP] SMP Enabled\n");
    } else {
        KPRINT("  [CAP] UP Only\n");
    }

    bh_boot_session_init(boot);

    init_subsystems();

    boot_selftest_report_t report;
    boot_selftest_run_stage(BOOT_TEST_STAGE_EARLY, &report);
    KPRINT("  [BOOT] Early initialization complete\n");

    bool video_mapped = runtime_try_boot_video(boot);
    runtime_maybe_boot_gui(video_mapped);
    boot_events_publish(BH_BOOT_STAGE_HAL, 10, BHARAT_STATUS_OK, "HAL HARDWARE DISCOVERY");
}

void boot_common_security(const boot_info_t *boot) {
    (void)boot;
    KPRINT("  [SEC] Running secure-boot verification...\n");
    if (bharat_secure_boot_verify_early() != 0) {
      kernel_panic("secure-boot verification failed");
    }
    bh_audit_log_event(0, "Kernel security initialization");
    (void)bharat_credentials_init();
    (void)bharat_isolation_init();
    (void)bharat_secure_boot_stage_hook(BHARAT_BOOT_STAGE_KERNEL,
                                        0xB4AA7001ULL);
    KPRINT("  [SEC] Secure-boot policy accepted.\n");

    KPRINT("  [ALGO] Initializing Capability Matrix...\n");
    algo_matrix_init();
    KPRINT("  [ALGO] Matrix Ready.\n");

    boot_selftest_report_t report;
    boot_selftest_run_stage(BOOT_TEST_STAGE_SECURITY, &report);
    KPRINT("  [BOOT] Security initialization complete\n");
    boot_events_publish(BH_BOOT_STAGE_SECURITY, 25, BHARAT_STATUS_OK, "SECURITY & CAPABILITIES");
}

static void boot_report_memory_model(void) {
    hal_mm_backend_caps_t backend;
    hal_mm_backend_caps(&backend);
    switch (backend.kind) {
    case HAL_MM_BACKEND_MMU_FULL:
        KPRINT("BOOT_MEMORY_MODEL: MMU\n");
        break;
    case HAL_MM_BACKEND_MMU_LITE:
        KPRINT("BOOT_MEMORY_MODEL: MMU_LITE\n");
        break;
    case HAL_MM_BACKEND_MPU_ONLY:
        if (!active_hal_mpu) {
            kernel_panic("this build needs a memory protection unit and the CPU has none");
        }
        KPRINT("BOOT_MEMORY_MODEL: MPU\n");
        break;
    default:
        KPRINT("BOOT_MEMORY_MODEL: NONE\n");
        break;
    }
}

void boot_common_memory(const boot_info_t *boot) {
    KPRINT("  [MM]  Initializing PMM...\n");

    // Abstracted PMM initialization - using the normalized boot info
    if (mm_pmm_init(boot->magic, boot) != 0) {
      kernel_panic("PMM initialization failed");
    }
    KPRINT("BOOT: pmm initialized\n");
    KPRINT("[BOOT] BOOT_MEMORY: MODULES_RESERVED\n");
    boot_events_publish(BH_BOOT_STAGE_MEMORY, 35, BHARAT_STATUS_OK, "PMM INITIALIZED");

    // Ensure hal_pt is initialized BEFORE VMM tries to map things / create address space
    hal_pt_init();
    hal_tlb_init();

    KPRINT("  [VMM] Initializing VMM...\n");
    if (mm_global_init() != 0) {
      kernel_panic("VMM initialization failed");
    }
    KPRINT("BOOT: vmm initialized\n");

    // The rest of the setup is handled through the hal_pt interface
    KPRINT("  [VMM] Architecture MMU mappings configured.\n");
    boot_events_publish(BH_BOOT_STAGE_MEMORY, 45, BHARAT_STATUS_OK, "VMM SUBSYSTEMS READY");
    boot_report_memory_model();

    const bharat_boot_policy_t *boot_policy = bharat_boot_active_policy();
#ifdef BHARAT_ENABLE_DEMAND_PAGING
    if (boot_policy->enable_zswap != 0U) {
      KPRINT("  [ZSWAP] Initializing Memory Compression...\n");
      if (zswap_init() != 0) {
        kernel_panic("ZSWAP initialization failed");
      }
      KPRINT("BOOT: zswap initialized\n");
    }
#else
    (void)boot_policy;
#endif

    boot_selftest_report_t report;
    boot_selftest_run_stage(BOOT_TEST_STAGE_MEMORY, &report);
    KPRINT("  [BOOT] Memory subsystem initialization complete\n");
}

static mk_channel_t g_scheduler_ai_channel;

static void kernel_ai_governor_init(void) {
  if (mk_establish_channel(0U, &g_scheduler_ai_channel) == 0) {
    KPRINT("  [AI]  Scheduler control channel ready.\n");
  } else {
    kernel_panic("failed to establish AI scheduler control channel");
  }
}

void boot_common_platform_services(const boot_info_t *boot) {
    (void)boot;
    const bharat_boot_policy_t *boot_policy = bharat_boot_active_policy();

    KPRINT("  [PTP] Initializing power/thermal/perf manager\n");
    if (ptp_init() != 0) {
      kernel_panic("power/thermal/perf init failed");
    }

    KPRINT("  [NUMA] Discovering topology\n");
    if (numa_discover_topology() != 0) {
      kernel_panic("numa topology discovery failed");
    }

    KPRINT("  [IRQ] Initializing global interrupt controller\n");
    hal_irq_init_boot();
    KPRINT("IRQ_GLOBAL_READY\n");

    KPRINT("  [TMR] Initializing global timer source\n");
    hal_timer_init();
    if (hal_timer_get_capabilities()->rate == HAL_TIMER_RATE_GUESSED) {
      KPRINT("  [TMR] CLOCK_RATE_GUESSED: no budgets of CPU time\n");
    }
    KPRINT("TIMER_GLOBAL_READY\n");

    KPRINT("  [DMA] Initializing HAL DMA backend\n");
    extern void hal_dma_backend_init(void) __attribute__((weak));
    if (hal_dma_backend_init) {
      hal_dma_backend_init();
    }
    KPRINT("DMA_GLOBAL_READY\n");

    arch_cpu_caps_init();
    if (arch_cpu_caps_system_finalize() != K_OK) {
      kernel_panic("CPU capability aggregation failed");
    }
    hal_discovery_publish_cpu_caps();
    arch_accel_caps_publish_target(&hal_get_system_discovery()->accel,
                                   arch_cpu_caps_system_all(),
                                   arch_cpu_caps_system_any());
    if (hal_hw_caps_publish_cpu() != K_OK || hal_hw_caps_finalize() != K_OK) {
      kernel_panic("hardware capability freeze failed");
    }
    KPRINT("  [CORE] Initializing primitive registry...\n");
    if (bh_kernel_primitive_registry_init(hal_get_internal_hw_caps()) != K_OK) {
      kernel_panic("primitive registry initialization failed");
    }
    arch_ext_state_boot_init();

    extern void bharat_algorithm_backends_init(void);
    bharat_algorithm_backends_init();

    KPRINT("  [PROFILE] Resolving execution mode and CPU partitions\n");
    if (bharat_execution_mode_init() != K_OK) {
      kernel_panic("execution mode/CPU partition initialization failed");
    }
    bharat_execution_mode_print_summary();

    /* The board can have more CPUs than this kernel was built for. */
    const uint32_t cpu_target = boot_policy->smp_target_cores < MAX_CPUS ?
                                boot_policy->smp_target_cores : MAX_CPUS;
    KPRINT("  [SCHED] Initializing global scheduler\n");
    if (sched_global_init(cpu_target) != 0 ||
        sched_system_enable() != 0) {
      kernel_panic("scheduler global initialization failed");
    }
    KPRINT("SCHED_GLOBAL_READY\n");

    // Initialize BSP SMP boot context and CPU records after global IRQ/timer/scheduler readiness.
    bh_smp_boot_primary_init();

    KPRINT("  [SMP] Initializing per-core URPC channels\n");
#ifdef BHARAT_CONFIG_MK_RING_CAPACITY
    const uint32_t urpc_ring_cap = (uint32_t)BHARAT_CONFIG_MK_RING_CAPACITY;
#else
    const uint32_t urpc_ring_cap = 32U;
#endif
    if (mk_init_per_core_channels(cpu_target, urpc_ring_cap) != 0) {
      kernel_panic("per-core urpc channel init failed");
    }
    if (bh_mk_fabric_init(cpu_target) != K_OK) {
      kernel_panic("message fabric init failed");
    }
    static const bh_mk_doorbell_ops_t doorbell = {.notify = kernel_ring_doorbell};
    bh_mk_register_doorbell(&doorbell);
    bh_smp_publish_global_readiness();

    KPRINT("  [SMP] Booting secondary cores\n");
    if (bh_smp_start_secondary_cpus(cpu_target) != 0) {
      kernel_panic("secondary core boot failed");
    }

    KPRINT("  [DEV] Initializing device framework\n");
    if (device_framework_init() != 0 ||
        device_register_builtin_drivers() != 0) {
      kernel_panic("device framework initialization failed");
    }

    // Trigger test for DMA capability resolution dumping
    extern void test_device_dma_dump(void);
    test_device_dma_dump();

#if !defined(BHARAT_COMPACT_RT_PROFILE)
    extern kstatus_t bh_edu_dma_self_test(void);
    (void)bh_edu_dma_self_test();
#endif

    KPRINT("  [SCHED] Scheduler initialized.\n");
    boot_events_publish(BH_BOOT_STAGE_SCHEDULER, 75, BHARAT_STATUS_OK, "SCHEDULER & DEVICES READY");

    KPRINT("  [AI] Calibrating hardware silicon metrics...\n");
    ai_sched_calibrate_silicon();
    KPRINT("  [AI] Calibration complete.\n");

    KPRINT("  [IPC] Initializing Async IPC subsystem...\n");
    ipc_async_init();
    KPRINT("  [IPC] Async IPC ready.\n");

    KPRINT("  [TRAP] Initializing syscall/trap gate...\n");

#ifdef BHARAT_ARCH_TRAP_UNSUPPORTED
    kernel_panic("Architecture trap path unsupported: runtime boot disabled for this target");
#endif

#include "personality/personality_hooks.h"
#include "bharat/personality/personality_interface.h"
#include "bh_personality_registry.h"

#if BHARAT_ENABLE_COMPAT_LINUX
    extern void linux_personality_init(void);
    linux_personality_init();
#endif
#ifdef BHARAT_ENABLE_PERSONALITIES
    extern void native_personality_init(void);
    native_personality_init();
#ifdef BHARAT_ENABLE_COMPAT_ANDROID
    extern void android_personality_init(void);
    android_personality_init();
#endif
#if BHARAT_ENABLE_SUBSYS_WINDOWS
    extern void windows_personality_init(void);
    windows_personality_init();
#endif
#endif

    personality_register_ops(personality_native_get_ops());

    if (trap_init() != K_OK) {
      kernel_panic("trap gate initialization failed");
    }
    KPRINT("  [TRAP] Ready.\n");

    if (boot_policy->enable_ai_governor != 0U) {
      kernel_ai_governor_init();
    }

    KPRINT("  [CPU] Enabling interrupts...\n");
    hal_cpu_enable_interrupts();
    KPRINT("  [CPU] Interrupts enabled.\n");

    boot_selftest_report_t report;
    boot_selftest_run_stage(BOOT_TEST_STAGE_IPC, &report);
    boot_selftest_run_stage(BOOT_TEST_STAGE_PLATFORM, &report);
    KPRINT("  [BOOT] Platform services initialization complete\n");
}

extern void kernel_run_boot_tests(void);
extern void hello_world_app(void);
extern void kernel_tester_app(void);
extern void bharat_demo_app_legacy(void);

extern int boot_video_map(const boot_info_t *boot);
#if BHARAT_BOOT_GUI
#include "device/input_handoff.h"
#endif
#include "device/watchdog.h"

static bool runtime_try_boot_video(const boot_info_t *boot_in) {
    if (!boot_in) return false;
    boot_info_t *boot = (boot_info_t *)boot_in;

    if (boot->console.type != BOOT_CONSOLE_FRAMEBUFFER) {
#if BHARAT_BOOT_GUI
        machine_display_caps_t caps = {0};
        extern int machine_get_display_caps(machine_display_caps_t *out) __attribute__((weak));
        if (machine_get_display_caps) {
            machine_get_display_caps(&caps);
        }
#else
        /*
         * Headless build.
         *
         * Do not actively discover/program optional graphical PCI hardware.
         */
        return false;
#endif
    }

    extern const boot_info_t *g_boot_info;
    if (g_boot_info && g_boot_info->console.type == BOOT_CONSOLE_FRAMEBUFFER) {
        boot->console = g_boot_info->console;
    }

    if (boot->console.type != BOOT_CONSOLE_FRAMEBUFFER) {
        return false;
    }

    if (boot_video_map(boot) != 0) {
        KPRINT("  [UI] Boot video explicitly mapping failed. Falling back to text.\n");
        return false;
    }

    KPRINT("  [UI] Boot video mapped safely.\n");
    return true;
}

static void runtime_maybe_boot_gui(bool video_mapped) {
#if BHARAT_BOOT_GUI
    if (video_mapped) {
        KPRINT("  [UI] Initializing boot GUI...\n");
        if (boot_gui_run() == 0) {
            KPRINT("  [UI] Boot framebuffer active.\n");
            (void)bh_input_devices_find(true);
        } else {
            KPRINT("  [UI] Boot GUI not available, text mode only.\n");
        }
    } else if (bh_input_devices_find(false)) {
        KPRINT("  [UI] The display broker drives the GPU.\n");
    } else {
        KPRINT("  [UI] Video handoff inactive or invalid. Booting serial UI fallback only.\n");
    }
#else
    (void)video_mapped;
#endif /* BHARAT_BOOT_GUI */
}

// Forward declaration for user-space initialization stub
extern void kernel_start_init_service(void);

static void runtime_enter_normal(const boot_info_t *boot) {
#ifdef BHARAT_ENABLE_BENCHMARKS
    /* Benchmark-only profiles run before userspace; some firmware paths do not
     * preserve a kernel command line, so compile-time opt-in is authoritative. */
#if !defined(BHARAT_COMPACT_RT_PROFILE)
    extern void bh_hmem_benchmark_run(void);
    bh_hmem_benchmark_run();
#endif
    while (1) {
        hal_cpu_halt();
    }
#endif
    bool video_mapped = runtime_try_boot_video(boot);
    runtime_maybe_boot_gui(video_mapped);

    boot_selftest_report_t report;
    boot_selftest_run_stage(BOOT_TEST_STAGE_RUNTIME, &report);
    KPRINT("  [BOOT] Runtime initialization complete\n");
    boot_events_publish(BH_BOOT_STAGE_USERSPACE, 100, BHARAT_STATUS_OK, "LAUNCHING USERSPACE");

    KPRINT("  [BOOT] Spawning first system service (sysmgr)...\n");
    kernel_start_init_service();

    /* This boot context runs as the idle thread, so a tick preempts it even in the
     * middle of a print, with the console lock held. Start the tick last and keep
     * it out until nothing but the first switch is left to do. */
    hal_irq_state_t irq_state = hal_irq_save_disable();
    if (sched_start_local(bharat_boot_active_policy()->timer_tick_hz) == 0) {
        KPRINT("  [TMR] Scheduler tick started\n");
        if (cap_remote_cpu_online() != K_OK) {
            KPRINT("  [CAP] The boot CPU cannot share capabilities\n");
        }
        bh_smp_release_secondary_cpus();
    } else {
        KPRINT("  [TMR] No scheduler tick; scheduling is cooperative\n");
    }
    hal_irq_restore(irq_state);

    // Force first reschedule to start sysmgr immediately
    bh_thread_yield();

    sched_idle_loop();
}

static void runtime_enter_diagnostic(const boot_info_t *boot) {
    bool video_mapped = runtime_try_boot_video(boot);
    runtime_maybe_boot_gui(video_mapped);

    boot_selftest_report_t report;
    boot_selftest_run_stage(BOOT_TEST_STAGE_RUNTIME, &report);
    KPRINT("  [BOOT] Runtime initialization complete\n");

    kernel_tester_app();

    // Controlled idle
    while (1) {
        hal_cpu_halt();
    }
}

static void runtime_enter_recovery(const boot_info_t *boot) {
    (void)boot;
    // Minimal recovery path. No generic tests, no GUI by default.
    KPRINT("  [BOOT] Recovery mode active.\n");

    boot_selftest_report_t report;
    boot_selftest_run_stage(BOOT_TEST_STAGE_RUNTIME, &report);
    KPRINT("  [BOOT] Recovery mode initialization complete\n");

    while (1) {
        hal_cpu_halt();
    }
}

static void runtime_enter_manufacturing(const boot_info_t *boot) {
    bool video_mapped = runtime_try_boot_video(boot);
    runtime_maybe_boot_gui(video_mapped);

    boot_selftest_report_t report;
    boot_selftest_run_stage(BOOT_TEST_STAGE_RUNTIME, &report);
    KPRINT("  [BOOT] Manufacturing mode initialization complete\n");

    while (1) {
        hal_cpu_halt();
    }
}

static void runtime_enter_benchmark(const boot_info_t *boot) {
    (void)boot;
    // Optional video map here but user said defaulting to text is cleaner
    // No generic boot test sweep by default

    boot_selftest_report_t report;
    boot_selftest_run_stage(BOOT_TEST_STAGE_RUNTIME, &report);
    KPRINT("  [BOOT] Benchmark mode initialization complete\n");

#ifdef BHARAT_ENABLE_BENCHMARKS
#if !defined(BHARAT_COMPACT_RT_PROFILE)
    extern void bh_hmem_benchmark_run(void);
    bh_hmem_benchmark_run();
#endif
#else
    KPRINT("BH_BENCH:RESULT=BLOCKED\nBH_BENCH:REASON=BENCHMARKS_DISABLED\n");
#endif

    while (1) {
        hal_cpu_halt();
    }
}

/* An automotive system is made of user programs, like every other one. */
static void runtime_enter_automotive(const boot_info_t *boot) {
    KPRINT("  [BOOT] Automotive mode active.\n");
    runtime_enter_normal(boot);
}

static void runtime_enter_legacy_bringup(const boot_info_t *boot) {
    bool video_mapped = runtime_try_boot_video(boot);
    runtime_maybe_boot_gui(video_mapped);

    boot_selftest_report_t report;
    boot_selftest_run_stage(BOOT_TEST_STAGE_RUNTIME, &report);
    KPRINT("  [BOOT] Runtime initialization complete\n");

    kernel_run_boot_tests();

    /* Apps */
    hello_world_app();
    kernel_tester_app();
    bharat_demo_app_legacy();

    while (1) {
      // Background AI
      hal_cpu_halt();
    }
}

void boot_common_runtime(const boot_info_t *boot) {
    bharat_boot_mode_t mode = (bharat_boot_mode_t)boot->selected_mode; // Resolved earlier

    KPRINT("  [BOOT] Runtime mode: ");
    KPRINT(bharat_boot_mode_name(mode));
    KPRINT("\n");
    KPRINT("  [BOOT] KERNEL_RUNTIME_READY\n");
#if defined(BHARAT_ENABLE_WATCHDOG)
    bh_system_watchdog_find();
#endif
    KPRINT("  [BOOT] USERSPACE_LAUNCH_BEGIN\n");

    switch (mode) {
        case BHARAT_BOOT_MODE_AUTOMOTIVE:
            KPRINT("  [BOOT] Entering automotive runtime\n");
            runtime_enter_automotive(boot);
            break;
        case BHARAT_BOOT_MODE_NORMAL:
        default:
            KPRINT("  [BOOT] Entering normal runtime\n");
            runtime_enter_normal(boot);
            break;
        case BHARAT_BOOT_MODE_DIAGNOSTIC:
            KPRINT("  [BOOT] Entering diagnostic runtime\n");
            runtime_enter_diagnostic(boot);
            break;
        case BHARAT_BOOT_MODE_RECOVERY:
            KPRINT("  [BOOT] Entering recovery runtime\n");
            runtime_enter_recovery(boot);
            break;
        case BHARAT_BOOT_MODE_MANUFACTURING:
            KPRINT("  [BOOT] Entering manufacturing runtime\n");
            runtime_enter_manufacturing(boot);
            break;
        case BHARAT_BOOT_MODE_BENCHMARK:
            KPRINT("  [BOOT] Entering benchmark runtime\n");
            runtime_enter_benchmark(boot);
            break;
            KPRINT("  [BOOT] Entering legacy bring-up runtime\n");
            runtime_enter_legacy_bringup(boot);
            break;
    }

    // Safety halt if runtime entry returns
    while(1) {
        hal_cpu_halt();
    }
}
