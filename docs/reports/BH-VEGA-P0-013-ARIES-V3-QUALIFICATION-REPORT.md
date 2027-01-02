# BH-VEGA-P0-013 — C-DAC ARIES v3.0 / THEJAS32 Qualification Report

## 1. WP-01 Audit Findings & Capability Matrix

An audit of the initial PR #1542 implementation identified seven structural gaps that have been resolved in BH-VEGA-P0-013:
1. **Synthetic tick loop**: `bh_rt_sched_run_iterations()` incremented `g_rt_ticks_ms` synthetically per loop iteration; replaced by hardware-driven `bh_rt_sched_run_for_ms()` + `wfi` idle (`bh_rt_test_tick_advance()` isolated to host unit tests).
2. **Global IRQ enable missing**: `hal_irq_init_boot()` enabled `mie` bits but never set `mstatus.MIE`; fixed via `thejas32_cpu_enable_global_irq()`.
3. **Blind exception skip**: `trap_handle()` incremented `mepc += 4` on synchronous exceptions; replaced with fail-closed fault diagnostics and `wfi` halt.
4. **PLIC claim/complete missing**: `mcause == 11` external interrupts were unhandled; implemented full PLIC priority/enable/threshold/claim/complete dispatch.
5. **Renode peripheral gaps**: `thejas32.repl` lacked `0x10000A00` Timer0 and `aries_v3.repl` used `SiFive_GPIO` causing unhandled `0x100` warnings; implemented `Thejas32Timer` and `Thejas32Gpio` in `Thejas32Peripherals.cs`.
6. **Scheduler & mutex gaps**: Added round-robin fairness for equal-priority tasks, `BH_RT_TASK_COMPLETED` for one-shot tasks, execution-time measurement, and strict `owner_task` enforcement in `bh_rt_mutex_unlock()`.
7. **Unconditional PASS markers**: `rt_boot.c` and `app01`..`app08` unconditionally printed `PASS`; gated `SCENARIO_COMPLETE` on `bh_aries_app_main()` return code and driver/read-back assertions.

| Feature / Subsystem | Status | Evidence |
|---|---|---|
| RV32IM + Zicsr Boot & SRAM Linker | **Simulator-Verified** | `isa_validator.py` (0 violations), Renode boot |
| THEJAS32 Timer0 (`0x10000A00`) & PLIC (`0x20010000`) | **Simulator-Verified** | Renode `Thejas32Timer` -> PLIC -> `mcause 11` (`APP_001`, `APP_009`) |
| Compact RT Scheduler & Sync (`rt_sync.c`) | **Simulator-Verified** + **Host-Verified** | `pytest quality/tests/aries_v3/`, Renode `APP_001`/`APP_009` |
| THEJAS32 UART0/1/2 (`NS16550`) | **Simulator-Verified** | Renode `uart0` console output |
| THEJAS32 GPIO0/1 (`Thejas32Gpio`) | **Simulator-Verified** | Renode zero-warning GPIO0/1 + LED connections |
| THEJAS32 SPI0 / SPI Flash / I2C / PWM / Display | **Build-Verified** | Cross-compiled RV32IM; Renode lacks native models (fail-closed) |
| Physical ARIES v3.0 Silicon Execution | **NOT_RUN** | No physical board attached in CI/VM |
| Hardware PMP / MMU Isolation | **UNSUPPORTED** | M-mode static trusted runtime (`BHARAT_PROFILE_NONE`) |

## 2. Embedded Memory-Budget Report

![ARIES v3.0 Configurable SRAM Budget Chart](aries_v3_memory_budget_chart.svg)

| Target Profile YAML | SRAM Budget | Heap | Stack | Status |
|---|---:|---:|---:|---|
| `riscv32_aries_v3_native_32k.yaml` | 32 KiB | 2 KiB | 2 KiB | Linker-enforced (`PASS`) |
| `riscv32_aries_v3_native_64k.yaml` | 64 KiB | 4 KiB | 2 KiB | Linker-enforced (`PASS`) |
| `riscv32_aries_v3_native_128k.yaml` | 128 KiB | 8 KiB | 4 KiB | Linker-enforced (`PASS`) |
| `riscv32_aries_v3_native_256k.yaml` | 250 KiB | 16 KiB | 4 KiB | Linker-enforced (`PASS`) |
| `riscv32_aries_v3_rt_bench.yaml` (`APP_009`) | 250 KiB | 16 KiB | 4 KiB | Linker-enforced + Renode `PASS` (43,512 B total SRAM) |

*Note: Smaller SRAM budgets (`32k`, `64k`, `128k`) are linker-enforced memory-budget experiments on the 256 KiB ARIES v3.0 platform, not separate physical board variants.*

## 3. Remaining Work & Limitations

1. **Physical Hardware Execution (`NOT_RUN`)**: Flashing and UART/oscilloscope timing validation on physical C-DAC ARIES v3.0 silicon remains pending board availability.
2. **Preemptive Independent Task Stacks**: The compact RT runtime (`rt_sync.c`) provides priority + round-robin cooperative/periodic callback execution. True preemptive multi-stack context switching (`context_switch.S` for RV32IM) is a follow-up milestone.
3. **Renode Peripheral Models for SPI/I2C/PWM**: Renode currently models Timer0/1/2, PLIC, GPIO0/1, and UART0/1/2. SPI Flash, I2C sensors, and PWM remain unmodeled in Renode and fail closed in drivers.
4. **Safety-Critical Disclaimer**: This qualification does **not** certify Bharat-OS on ARIES v3.0 for safety-critical automotive, medical, drone, or industrial deployment.
