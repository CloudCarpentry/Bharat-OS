# BH-MICRO-001 — Compact Embedded Linker and Boot Memory Layout

**Branch:** `feature/bh-micro-001-embedded-memory-layout` (base: `developer` at `c933973`)  
**Status:** Ready for Review  
**Scope:** 3 MiB RV32 MPU compact target (`riscv32_rtos_mpu_3m_headless`), 2 MiB & Flash/XIP feasibility analysis, boot-memory layout validator & negative tests.

---

## 1. Existing (3.75 MiB) vs. Proposed (3 MiB) Memory Layout

### Existing Baseline (`riscv32_rtos_mpu_small_headless`, 3840K = 3.75 MiB)
```text
0x80000000 ┌──────────────────────────────────────────┐
           │ Kernel ELF (.text/.rodata/.data/.bss)    │  1,338,404 B (1.28 MiB)
0x80147000 ├──────────────────────────────────────────┤
           │ Free / PMM RAM                           │
0x801E0000 ├──────────────────────────────────────────┤
           │ init_module.bin (QEMU initrd @ ram/2)    │    124,864 B (121.9 KiB)
0x80200000 ├──────────────────────────────────────────┤
           │ Free / FDT headroom                      │
0x80280000 ├──────────────────────────────────────────┤
           │ MPU User Window (1 MiB, 0x100000)        │  1,048,576 B (1.00 MiB)
0x80380000 ├──────────────────────────────────────────┤
           │ Top headroom / QEMU FDT                  │    262,144 B (256 KiB)
0x803C0000 └──────────────────────────────────────────┘  (3.75 MiB = 3,932,160 B)
```
**Why 3 MiB failed on the baseline:** `0x80280000 + 0x100000 = 0x80380000`, which exceeds 3 MiB (`0x80300000`) by 512 KiB.

### Proposed Compact Layout (`riscv32_rtos_mpu_3m_headless`, 3072K = 3.00 MiB)
```text
0x80000000 ┌──────────────────────────────────────────┐
           │ Kernel ELF (.text/.rodata/.data/.bss)    │  1,338,404 B (1.28 MiB)
0x80147000 ├──────────────────────────────────────────┤
           │ Free / PMM RAM                           │   ~233,472 B (228 KiB)
0x80180000 ├──────────────────────────────────────────┤
           │ init_module.bin (QEMU initrd @ ram/2)    │    124,864 B (121.9 KiB)
0x8019F000 ├──────────────────────────────────────────┤
           │ Alignment gap                            │   ~135,168 B (132 KiB)
0x801C0000 ├──────────────────────────────────────────┤
           │ MPU User Window (1 MiB, 0x100000)        │  1,048,576 B (1.00 MiB)
0x802C0000 ├──────────────────────────────────────────┤
           │ Top headroom + QEMU-generated FDT        │    262,144 B (256 KiB)
0x80300000 └──────────────────────────────────────────┘  (3.00 MiB = 3,145,728 B)
```
`0x801C0000` is 256 KiB-aligned (`WINDOW_ALIGNMENT = 0x40000`) and 64 KiB granule-aligned (`0x10000`), completely clear of `kernel.elf` (`0x80000000..0x80147000`), `init_module.bin` (`0x80180000..0x8019F000`), and QEMU FDT at top of RAM (`~0x802FE000`).

---

## 2. Reproducible 3 MiB Boot & Runtime Workload Evidence

- **Target YAML:** [`delivery/targets/qemu/riscv32_rtos_mpu_3m_headless.yaml`](../../delivery/targets/qemu/riscv32_rtos_mpu_3m_headless.yaml)
- **Boot Contract:** [`quality/contracts/boot/headless_boot_contract.yaml`](../../quality/contracts/boot/headless_boot_contract.yaml)
- **Evidence JSON:** `build/evidence/riscv32_rtos_mpu_3m_headless_evidence.json`
- **Observed Result:** **PASS (20/20 required markers, 0 forbidden markers)** including:
  - `BOOT_MEMORY_MODEL: MPU`, `RT_REGIONS: INSTALLED`
  - `RT_SUPERVISOR: ENTERED`, `RT_PROGRAMS: RUNNING`
  - `USER_EXCEPTION: program stopped, pid=11 code=0x5 ip=0x802813cc address=0x8027fffc` -> `RT_PROGRAMS: ISOLATED` (PMP isolation verified)
  - `RT_PROGRAMS: RESTARTED`, `RT_TIMER: ACTIVE`, `RT_IRQ: ACTIVE`, `RT_SCHEDULER: ACTIVE`
  - `RT_PROGRAMS: SHARED_MEMORY`, `RT_PROGRAMS: MEMORY_LIMIT`, `RT_PROGRAMS: PRIVATE_MEMORY`, `RT_PROGRAMS: THREADS`, `RT_PROGRAMS: EXECUTABLES`, `RT_PROGRAMS: LIBC`, `RT_RUNTIME: STABLE`

---

## 3. Before-and-After Footprint Comparison

| Metric | `riscv32_rtos_mpu_small_headless` (3.75 MiB) | `riscv32_rtos_mpu_3m_headless` (3.00 MiB) |
|---|---:|---:|
| Configured RAM | 3,932,160 B (3,840 KiB) | **3,145,728 B (3,072 KiB)** |
| Packaged ELF | 710,804 B | 710,804 B |
| Flash / Load Bytes | 528,100 B | 528,100 B |
| Kernel Static RAM | 1,338,404 B | 1,338,404 B |
| MPU User Window | 1,048,576 B (`0x80280000`) | 1,048,576 B (`0x801C0000`) |
| Remaining Headroom (after Kernel Static) | 2,593,756 B | **1,807,324 B (-786,432 B)** |
| QEMU Boot Status | **PASS** (20/20) | **PASS** (20/20) |

---

## 4. 2 MiB Qualification Result (`FAIL` — Exact Blocking Analysis)

- **Empirical Window Sizing:** Testing `BHARAT_MPU_USER_SIZE=0x80000` (512 KiB) failed with `INIT_LOAD_FAIL: stage=USER_MEMORY status=K_ERR_NO_RESOURCES`; `0xC0000` (768 KiB) failed at `RT_SUPERVISOR_ERROR: memory step 059`. The full `rt-supervisor` + `rt_task` + `rt_libc` suite requires `0x100000` (1 MiB).
- **2 MiB (`2,097,152` B) Budget vs. Actual Requirement:**
  - Kernel static RAM (`1,338,404` B) + `init_module.bin` (`124,864` B) + 1 MiB MPU user window (`1,048,576` B) + FDT/alignment (`~16,384` B) = **`2,528,228` B (`2.41 MiB`)**.
  - **Exact Shortage:** **`~431 KiB`** (`431,076` B).
  - **QEMU `initrd` Collision:** At `-m 2M`, QEMU places `-initrd` at `0x80100000..0x8011E7C0`, overlapping kernel `.bss` (`0x80081000..0x80147000`).

---

## 5. Flash and XIP Feasibility (`stm32f407_discovery`, `hifive1_rev_b`)

- Kernel `.text` (`486,868` B) + `.rodata` (`40,480` B) + `.data` LMA (`752` B) = **`528,100` B (`515.7 KiB`)** in Flash.
- Kernel `.data` + `.bss` + `.pstore` = **`747,929` B (`730.4 KiB`)** in SRAM.

| Board | Flash Budget | Flash Fit? | SRAM Budget | SRAM Fit? | Qualification Status |
|---|---|---|---|---|---|
| `stm32f407_discovery` | 1,024 KiB | Yes (515.7 KiB) | 128 KiB (+64 KiB CCM) | No (730.4 KiB, 5.7x over) | **BLOCKED** |
| `hifive1_rev_b` | 4,096 KiB | Yes (515.7 KiB) | 16 KiB DTIM | No (730.4 KiB, 45.6x over) | **BLOCKED** |

*(Ordinary QEMU `virt` RAM is never represented as physical flash.)*

---

## 6. Build and Run Commands

### Linux / WSL
```bash
python3 tools/build.py all --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_3m_headless.yaml --smoke
```

### Windows PowerShell
```powershell
python tools/build.py all --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_3m_headless.yaml --smoke
```

---

## 7. Follow-Up Tasks for Remaining Memory Consumers

To unlock **2 MiB**, **1 MiB**, and **512 KiB** (and physical MCU XIP boards):
1. **BH-KDS-001D / Per-CPU sizing**: Bound `g_cpu_locals` (`299,340` B on RV32 MPU) for `BHARAT_MAX_CORES=1`.
2. **BH-KDS-004 / Bounded IRQ & IPC tables**: Profile-size `g_irq_descriptors` (`98,609` B) and `g_endpoints`/`g_channels` (`109,124` B).
3. **BH-MICRO-002 / Linker alignment & static composition**: Reduce `ALIGN(65536)` `.bss` padding (`63,127` B) where PMP/MPU does not require 64 KiB `.bss` alignment, and exclude `k_test_support` (`36,372` B) on release micro profiles.
