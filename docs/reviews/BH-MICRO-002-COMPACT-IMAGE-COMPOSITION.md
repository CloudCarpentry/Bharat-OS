# BH-MICRO-002 — Compact Production Image Composition

**Branch:** `feature/bh-micro-002-compact-image-composition` (base: `developer` at `acc20e6`)  
**Status:** Ready for Review  
**Scope:** RV32 linker padding elimination (`core/arch/riscv/riscv32/boot/boot.S`, `core/kernel/linker_riscv32.ld`, `delivery/linker/templates/riscv32_sv32.ld.in`), `BHARAT_ENABLE_KERNEL_SELFTESTS` production gating (`core/kernel/CMakeLists.txt`, `core/kernel/include/bharat_config.h.in`), and 2 MiB reassessment.

---

## 1. Linker Padding Root Cause & Elimination

- **Root Cause:** `core/arch/riscv/riscv32/boot/boot.S` used `.align 16` (`2^16 = 65,536` bytes) instead of `.balign 16` (16-byte ABI stack alignment) for `stack_bottom` inside `.bss`, forcing `core/kernel/linker_riscv32.ld` to align `.bss` to 64 KiB and creating **63,127 bytes** of wasted padding.
- **Fix:** Changed `boot.S` to `.balign 16` and `.bss` alignment in `linker_riscv32.ld` and `riscv32_sv32.ld.in` to `ALIGN(4096)` (4 KiB page/PMP granularity).
- **Measured Result (`riscv32_rtos_mpu_3m_headless`, selftests ON):**
  - `linker_padding_bytes`: `63,127` B → **`3,031` B** (**-60,096 B / -58.7 KiB**)
  - `physically_occupied_ram_bytes`: `1,338,404` B → **`1,223,668` B** (**-114,736 B / -112.0 KiB**)
  - `packaged_file_bytes`: `710,804` B → **`649,388` B** (**-61,416 B / -60.0 KiB**)

---

## 2. Production vs. Self-Test Composition (`BHARAT_ENABLE_KERNEL_SELFTESTS`)

- Gated `src/tests/ktest_sched.c`, `src/tests/sched/test_sched_invariants.c`, `src/tests/ktest_prot_domain.c`, and `src/tests/ktest_basic_sanity.c` in `core/kernel/CMakeLists.txt` on `BHARAT_ENABLE_KERNEL_SELFTESTS` (fixing an `undefined symbol: current_mock_cpu` link error when selftests are disabled).
- Exported `#cmakedefine01 BHARAT_ENABLE_KERNEL_SELFTESTS` in `core/kernel/include/bharat_config.h.in` for reproducible build configuration evidence.
- **Measured Production ELF (`riscv32_rtos_mpu_3m_headless`, `BHARAT_ENABLE_KERNEL_SELFTESTS=OFF`):**
  - `packaged_file_bytes`: **`591,212` B** (-119,592 B vs. baseline)
  - `flash_storage_bytes`: **`473,088` B** (-55,012 B vs. baseline)
  - `physically_occupied_ram_bytes`: **`1,168,712` B** (`1.11 MiB`, **-169,692 B / -165.7 KiB** vs. baseline)

---

## 3. Reassessment of 2 MiB (`2,097,152` B) Target

Combining **PR A (`BH-KDS-006`, -26,880 B `g_channels`)** and **PR B (`BH-MICRO-002`, -169,692 B padding + selftests)**:
- Kernel static RAM: **`~1,141,832` B (`1.09 MiB`)**
- `init_module.bin`: `124,864` B (`121.9 KiB`)
- Required MPU user window (`rt-supervisor` + `rt_task` + `rt_libc`): `1,048,576` B (`1.00 MiB`)
- FDT + alignment: `~16,384` B
- **Combined Minimum RAM:** **`~2,331,656` B (`2.22 MiB`)** — still **`~234 KiB`** above 2 MiB, and QEMU `virt -m 2M` places `-initrd` at `0x80100000` (inside kernel `.bss`).
- **Conclusion:** **2 MiB is NOT claimed.** Remaining blockers are `g_cpu_locals` (`299,264` B), `g_pmm_cores` + `g_mon_vm_core_states` (`201,298` B), `g_irq_descriptors` (`67,584` B), and the `1 MiB` MPU user window.
