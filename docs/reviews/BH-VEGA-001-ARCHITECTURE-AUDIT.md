# BH-VEGA-001: Architecture Audit for C-DAC ARIES v3.0 / THEJAS32

**Date:** 2027-01-02  
**Branch:** `feature/bh-vega-p0-aries-v3` (branched from `origin/developer`)  
**Target Hardware:** C-DAC ARIES v3.0 (THEJAS32 SoC, VEGA ET1031 RV32IM @ 100 MHz, 256 KiB SRAM, 2 MiB external SPI Flash, Machine-mode only)

---

## 1. Executive Summary

The current `origin/developer` branch provides a strong architectural foundation for embedded board manifests (`platform/boards/`), Jinja2 linker generation (`tools/board/linker_generator.py`), target YAML resolution (`tools/build/`), industry pack composition (`delivery/packs/`), and Renode/QEMU runners. However, **running Bharat-OS on the C-DAC ARIES v3.0 / THEJAS32 hardware is currently blocked by four structural gaps**:

1. **ISA & Toolchain Mismatch**: RV32 builds hardcode `-march=rv32g -mabi=ilp32d` (`delivery/cmake/modules/BharatCommon.cmake`), unconditionally assemble FPU instructions (`fsd`/`fld`/`fcsr` in `core/arch/riscv/common/context_switch.S`), execute `amoswap.w.aqrl` in `boot.S`, and rely on compiler `__atomic_*_{1,2,4,8}` builtins that require the `A` extension.
2. **Privilege & Memory Protection Assumptions**: RV32 builds only support `MMU_LITE` (S-mode + OpenSBI + `Sv32`) or `MPU_ONLY` (M-mode + mandatory PMP). There is no validated `NONE` / no-protection M-mode RT runtime, and `hal_tlb_flush()` / `hal_pt_riscv32.c` unconditionally emit `sfence.vma` and `satp` accesses.
3. **SRAM Footprint (~2.5 MiB vs. 250 KiB)**: Default kernel data structures (`BOOT_STACK_SIZE = 16 KiB`, `KERNEL_STACK_SIZE = 16 KiB`, `THREAD_MAX_PER_CPU = 128`, `RT_POOL` 60 KiB reservation, `pmm_pcache_t` 6+ KiB/core, `kcache_t` 1.6 KiB/cache, `page_t` 48 B/page, 64 KiB native embedded stack) exceed the 250 KiB usable SRAM budget by ~10x.
4. **Board, Linker & Driver Gaps**: `board.schema.yaml` / `linker_generator.py` lack `bootrom_reserved` SRAM exclusion and non-memory-mapped SPI flash representation; `core/arch/riscv/common/plic_irq.c` hardcodes QEMU `virt` PLIC (`0x0c000000`); and concrete THEJAS32 UART, GPIO, Timer, SPI, I2C, PWM, and SPI-Flash drivers do not yet exist.

---

## 2. Existing Support vs. Missing Support

| Subsystem | Existing Support in `origin/developer` | Missing for ARIES v3.0 / THEJAS32 |
|---|---|---|
| **RV32 Startup & Trap** | `core/arch/riscv/riscv32/boot/boot.S`, `common/trap_entry.S`, `include/riscv_priv.h` (`BHARAT_RISCV_PRIV_MODE_M`) | `boot.S` uses `amoswap.w.aqrl`; `hart_entry.S` hardcodes `0x02000000` CLINT; `context_switch.S` unconditionally assembles `fsd`/`fld` |
| **Atomics & Sync** | `atomic64_fallback.c` (`*_8` via `spin_lock_irqsave`) | No 1/2/4-byte software atomic fallbacks (`__atomic_*_{1,2,4}`, `__atomic_test_and_set`); `atomic64_shim.c` uses `__atomic_exchange_n` |
| **Memory Allocators** | `pmm_buddy.c`, `slab.c`, `rt_pool.c` (`BHARAT_KMEM_ALLOCATOR=RT_POOL`) | `RT_POOL` defaults to 60 KiB; `pmm_pcache.h` allocates 4-node NUMA arrays (~6 KiB/core); `slab.h` `kcache_t` is ~1.6 KiB each |
| **Scheduler & Stacks** | `sched.c`, `sched_internal.h`, `process_limits.h`, `BHARAT_MAX_CORES=1` | `KERNEL_STACK_SIZE=16384`, `BOOT_STACK_SIZE=16384`, `THREAD_MAX_PER_CPU=128` (~60+ KiB) |
| **Board Framework** | `tools/board/{manifest,validate,linker_generator,catalogue,qualify}.py`, `tools/schemas/board.schema.yaml` | `protection.model: NONE` is in schema, but `validate.py` requires `flash >= 16K`; no `bootrom_reserved` or non-XIP SPI flash schema fields |
| **Linker Scripts** | `delivery/linker/templates/riscv32_mcu.ld.in` (Flash XIP + `.data` LMA copy) | No `riscv32_mcu_sram.ld.in` for SRAM-resident BootROM-loaded images; CMake still hardcodes `core/kernel/linker_riscv32.ld` |
| **Native Runtime** | `BHARAT_USERSPACE_RUNTIME_MODEL` (`DIRECT`, `STATIC`, `LIGHT`, `FULL`) | No explicit compact M-mode trusted RT profile (`NONE` protection); `BHARAT_NATIVE_EMBEDDED_STACK_SIZE` defaults to 64 KiB |
| **Driver Abstractions** | `driver_core.h`, `uart_driver.h`, `gpio_core.h`, `spi_core.h`, `i2c_core.h`, `pwm_core.h`, `hal_timer.h`, `hal_irq.h` | No THEJAS32 concrete drivers; `plic_irq.c` hardcodes QEMU `virt` (`0x0c000000`); `hal_timer.c` uses `rdtime` CSR; `pwm_core` lacks ops |
| **Renode Integration** | `tools/runners/runner_renode.py`, `delivery/targets/renode/{stm32f4_discovery,arm64_renode_ecu_fan}.yaml` | Zero `.repl`/`.resc` files in repo; `runner_renode.py` assumes `0x40000000`/`0x48000000` load addresses for non-`stm32` targets |
| **Target & Pack Resolver** | `tools/build/target_resolver.py`, `tools/pack_resolver/`, `delivery/packs/` | `delivery/targets/boards/` does not exist; `components.schema.yaml` / `pack.schema.yaml` only allow `[MMU_FULL, MMU_LITE, MPU_ONLY]` |
| **Footprint & Bench** | `tools/build/{footprint,elf_measurement}.py`, `tools/bench/{elf_footprint,run_arch_comparison}.py`, `delivery/configs/footprint/footprint_matrix.csv` | No `micro_riscv32` / `aries_v3` 250 KiB budget entry in `footprint_matrix.csv`; no automated ELF ISA instruction validator |
| **GitHub Actions CI** | `gate1-pr-fast.yml`, `gate2-kernel-invariants.yml`, `gate3-optimized-runtime.yml`, `gate4-nightly-qualification.yml` | No Renode CI job; no `.github/workflows/vega-aries-ci.yml` |

---

## 3. RV32IM Incompatibilities (Detailed)

1. **Compiler Flags (`delivery/cmake/modules/BharatCommon.cmake:104-108, 136-138`)**:
   - Currently forces `-march=rv32g -mabi=ilp32d -mcmodel=medany` whenever `BHARAT_ARCH_BITS == 32`.
   - `rv32g` enables `I`, `M`, `A`, `F`, `D` and `ilp32d` enables hardware double-precision FP ABI.
   - **Required for THEJAS32 / VEGA ET1031**: `-march=rv32im_zicsr -mabi=ilp32 -mcmodel=medany` (or `-march=rv32im_zicsr_zifencei` if `fence.i` is required and supported; `zifencei` must be guarded or avoided if not present).
2. **`A` Atomic Extension (`amoswap`, `lr.w`, `sc.w`, `__atomic_*`)**:
   - `core/arch/riscv/riscv32/boot/boot.S:20`: `amoswap.w.aqrl t1, t1, (t0)` — illegal instruction on RV32IM.
   - `core/arch/riscv/riscv32/cpu_caps.c:11-14`: Unconditionally advertises `ARCH_CPU_FEAT_COMMON_STRONG_ATOMICS`.
   - `core/arch/riscv/riscv32/atomic64_shim.c:23`: Uses `__atomic_exchange_n`.
   - `core/kernel/include/atomic.h` & `spinlock.h`: All 1/2/4-byte atomics and `spin_lock` use `__atomic_*` compiler builtins which fail to link without `A` unless single-core IRQ-masked software primitives (`__atomic_load_{1,2,4}`, `__atomic_store_{1,2,4}`, `__atomic_exchange_{1,2,4}`, `__atomic_compare_exchange_{1,2,4}`, `__atomic_fetch_{add,sub,or,and,xor}_{1,2,4}`, `__atomic_test_and_set`) are provided.
3. **`F`/`D` Floating-Point Extension**:
   - `core/arch/riscv/common/context_switch.S:104-184`: `riscv_fp_state_save` and `riscv_fp_state_restore` unconditionally emit `fsd`, `fld`, and `fcsr` CSR instructions, which fail assembly under `-march=rv32im_zicsr`.
4. **`S`-mode / `Sv32` / `PMP` Assumptions**:
   - `core/kernel/CMakeLists.txt:228`: Always compiles `hal_pt_riscv32.c` (`sfence.vma`, `satp`).
   - `core/arch/riscv/riscv32/hal_cpu.c:167-170`: `hal_tlb_flush()` unconditionally emits `sfence.vma`.
   - `core/arch/riscv/riscv32/hal_timer.c:50-59`: Unconditionally reads `rdtime`/`rdtimeh` CSRs (requires `Zicntr`).
   - `core/arch/riscv/riscv32/pmp/hal_pmp_rv32.c`: Probes `pmpcfg0..3` / `pmpaddr0..15`, which trap if PMP CSRs are not implemented.

---

## 4. Current Memory Consumers (250 KiB Budget Analysis)

To fit within **250 KiB usable SRAM** (256 KiB total minus 6 KiB BootROM reservation at `0x0023E800..0x00240000`), the following default allocations must be parameterized via profile-aware capacities:

| Consumer | Current Default (RV32) | Target Compact RT Budget | Required Mechanism |
|---|---|---|---|
| `BOOT_STACK_SIZE` (`boot.S` + `multicore.c`) | 16 KiB + 16 KiB = 32 KiB | 2 KiB – 4 KiB (single boot/IRQ stack) | Parameterize via `BHARAT_BOOT_STACK_SIZE`; avoid duplicate stack in `multicore.c` when `MAX_CORES == 1` |
| `KERNEL_STACK_SIZE` (`sched_internal.h`) | 16 KiB / thread | 1.5 KiB – 2 KiB / thread | Parameterize via `BHARAT_KERNEL_STACK_SIZE` |
| `THREAD_MAX_PER_CPU` / `PROCESS_MAX_PER_CPU` | 128 threads / 32 procs (~60+ KiB) | 8–16 threads / 1–4 procs (~4–8 KiB) | Profile-aware `BHARAT_MAX_THREADS_PER_CPU` & `BHARAT_MAX_PROCESSES_PER_CPU` |
| `RT_POOL` (`rt_pool.c`) | 60 KiB static pages | 8–16 KiB configurable pool | Parameterize object counts via `BHARAT_RT_POOL_*` or compact preset |
| `pmm_pcache.h` (`g_pmm_cores`) | ~6 KiB / core (4 NUMA nodes × 128 entries + 256 inbox) | 0 B (disabled when `MAX_CORES == 1` & `!NUMA`) | Guard `node_caches` / `pmm_remote_inbox_t` behind `BHARAT_ENABLE_NUMA` / `MAX_SUPPORTED_CORES > 1` |
| `slab.h` (`kcache_t`) | ~1.6 KiB × 7 caches (~15 KiB) | Excluded when `BHARAT_KMEM_ALLOCATOR=RT_POOL` | Ensure `slab.c` is not linked/allocated when `RT_POOL` is selected |
| `BHARAT_NATIVE_EMBEDDED_STACK_SIZE` | 64 KiB | 2 KiB – 4 KiB | Override in compact RT target/profile |
| `multikernel.c` (`g_channels`) | 8 endpoints × ring | Minimal/disabled for single-core RT | Guard uRPC/multikernel rings when `MAX_SUPPORTED_CORES == 1` |

---

## 5. Proposed Implementation Boundaries

1. **No Separate Kernel Fork**: All compact RT behavior is controlled via CMake/Kconfig-style compile-time options in `core/kernel/include/bharat_config.h.in` and `CMakeLists.txt`, preserving `MMU_FULL`, `MMU_LITE`, and `MPU_ONLY` on all existing targets.
2. **Explicit `NONE` (Trusted M-Mode RT) Protection Profile**:
   - Add `BHARAT_PROFILE_NONE` / `BHARAT_TRUSTED_RT_MODE` as an explicit, validated configuration state when `BHARAT_DEVICE_PROFILE == MICRO` (or `BHARAT_EXECUTION_PROFILE == RT`) and `BHARAT_PROTECTION_MODEL == NONE` on `rv32-mcu` (`aries_v3`).
   - Reject `BHARAT_ENABLE_MMU=OFF` + `BHARAT_ENABLE_MPU=OFF` on any non-MCU/non-trusted profile (fail closed).
3. **Board-Driven Linker & MMIO**:
   - `platform/boards/aries_v3/board.yaml` is the single source of truth for SRAM (`0x00200000..0x0023E800`), BootROM reservation (`0x0023E800..0x00240000`), non-XIP SPI Flash (2 MiB), and MMIO peripherals.
   - `delivery/linker/templates/riscv32_mcu_sram.ld.in` places `.init`, `.text`, `.rodata`, `.data`, `.bss`, heap, and stacks strictly within usable SRAM, with link-time assertions preventing overflow into `bootrom_reserved`.
4. **Driver Layering**:
   - Concrete THEJAS32 drivers live under `core/drivers/{serial,gpio,timer,irq,spi,i2c,pwm,flash,display}/thejas32/` (or existing bus directories) implementing Bharat-OS `driver_core` / `hal` contracts, completely decoupled from application code.
5. **Applications & Packs**:
   - Each of the 8+ example applications (`APP-001`..`APP-008`) is an independently selectable target under `delivery/targets/boards/` and `delivery/targets/renode/`, sharing reusable libraries under `experience/apps/aries_v3/`.

---

## 6. Risk of Regressions on Existing Platforms

| Risk | Affected Targets | Mitigation |
|---|---|---|
| Changing `BharatCommon.cmake` `-march`/`-mabi` breaks `rv32_virt` or `hifive1_rev_b` | `riscv32_*` QEMU targets | Default `riscv32` remains `rv32g` / `ilp32d` unless `BHARAT_ISA_BASELINE` is explicitly `RV32IM` / `rv32im_zicsr` |
| Software atomic fallbacks accidentally linked on `rv32g` | `riscv32` SMP / MPU targets | Compile `atomic_rv32im_fallback.c` ONLY when `__riscv_atomic` is not defined |
| Lowering `KERNEL_STACK_SIZE` / `THREAD_MAX_PER_CPU` starves desktop/MPU targets | `x86_64`, `arm64`, `riscv64`, `arm32`, `riscv32` | Only apply compact capacities when `BHARAT_COMPACT_RT_PROFILE` / `BHARAT_DEVICE_PROFILE == MICRO` is enabled |
| Parameterizing `plic_irq.c` breaks QEMU `virt` PLIC | `riscv32_virt`, `riscv64_virt` | Default PLIC base/sources to QEMU `virt` (`0x0c000000`, `96`) when board override is not set |
| Modifying `board.schema.yaml` breaks existing 4 boards | `hifive1_rev_b`, `stm32f407_discovery`, `qemu_virt_arm32`, `rv32_virt` | Make all new schema fields (`reserved`, `storage`, `sram_only` / `execution_mode`) optional; run `nirmaan verify --all-boards` and `pytest quality/tests/board/` |
