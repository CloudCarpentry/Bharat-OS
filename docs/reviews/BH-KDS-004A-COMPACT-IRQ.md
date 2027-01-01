# BH-KDS-004A — Board-Aware Compact Interrupt Data Structures

**Branch:** `feature/bh-kds-004a-compact-irq` (base: `developer` at `e25c343`)  
**Status:** Ready for Review  
**Scope:** Profile/board-aware IRQ capacities (`BHARAT_IRQ_MAX_DESCRIPTORS`, `BHARAT_IRQ_MAX_SHARED_ACTIONS`, `BHARAT_IRQ_MAX_DOMAINS`, `BHARAT_IRQ_MAX_MAPPINGS`, `BHARAT_IRQ_DEFERRED_QUEUE_CAPACITY`), `irq_domain` overflow-safe range check & failed-callback rollback, and fresh 2 MiB feasibility reassessment.

---

## 1. Fresh Combined Baseline vs. After BH-KDS-004A

Measured directly from linked ELF and LLD `.map` artifacts on `developer` (`e25c343`, including PRs #1294, #1295, #1299):

| Target | Baseline RAM (B) | After 004A RAM (B) | Delta | `g_irq_descriptors` | `g_deferred_pools` + `slots` |
|---|---:|---:|---:|---:|---:|
| `riscv32_rtos_mpu_3m_headless` | 926,876 | **878,384** | **-48,492 B (-47.4 KiB)** | 67,584 → **23,552 B** | 3,584 → **896 B** |
| `arm32_rtos_mpu_headless` | 918,520 | **869,368** | **-49,152 B (-48.0 KiB)** | 67,584 → **23,552 B** | 3,584 → **896 B** |
| `riscv32_mmu_lite_headless` | 4,414,920 | **4,402,684** | **-12,236 B** | 67,584 → 67,584 B | 28,672 → **14,336 B** |
| `arm32_mmu_lite_headless` | 4,411,920 | **4,399,632** | **-12,288 B** | 67,584 → 67,584 B | 28,672 → **14,336 B** |
| `x86_64_desktop_headless` | 6,807,382 | 6,807,446 | +64 B (preserved) | 88,064 → 88,064 B | 49,152 → 49,152 B |

*Note: `g_domains` (`896` B on 32-bit, `1,536` B on 64-bit) and `g_maps` (`8,192` B on 32-bit, `12,288` B on 64-bit) are preserved in `irq_domain.c` with `BHARAT_IRQ_MAX_DOMAINS`/`MAPPINGS` honoring `plic-root` (`128` entries) and `arm32` (`256` entries) without silent namespace truncation.*

---

## 2. Correctness & Real-Time Properties

- **Constant-Time Lookup Preserved:** Direct `O(1)` `g_irq_descriptors[virq]` lookup preserved; no dynamic allocation, hash resizing, or global locks added.
- **IRQ Domain Safety Fixes (`core/kernel/src/device/irq_domain.c`):**
  - Fixed `irq_domain_virq_in_range()` to use overflow-safe `(uint32_t)(virq - domain->irq_base) < domain->irq_count`.
  - Added slot rollback in `irq_domain_map()` when `domain->map()` returns `< 0`.
- **Tests Added:**
  - `quality/tests/host/test_irq_host.c`: `test_irq_domain_rollback_and_overflow()`, `test_irq_boundary_and_latency()` (22/22 scenarios passing).
  - `tools/build/tests/test_irq_config.py`: CMake `AUTO` resolution, desktop default preservation, and invalid-value rejection (8/8 passing).

---

## 3. Reassessment of 2 MiB (`2,097,152` B) RV32 MPU Target

With `878,384` B (`857.8 KiB`) kernel static RAM (`0x80000000..0x800D7000`):
- Kernel no longer overlaps QEMU's `-initrd` at `0x80100000..0x8011E7C0` (`124,864` B).
- **Remaining Blocker:** The full `rt-supervisor` + `rt_task` + `rt_libc` suite requires a `1 MiB` (`0x100000`) MPU user window (`0x80120000 + 0x100000 = 0x80220000 > 0x80200000`), leaving a **`~128 KiB` placement gap** above `init_module.bin` in QEMU `virt -m 2M`.
- **Status:** **2 MiB is NOT claimed**; 3 MiB (`riscv32_rtos_mpu_3m_headless`) remains the smallest qualified QEMU RV32 MPU target.

---

## 4. Verification Summary

- `ctest --test-dir build/host-test --output-on-failure`: **232/232 passed** (including all 22 IRQ host scenarios)
- `python3 -m pytest -q tools/build/tests/test_irq_config.py`: **8/8 passed**
- `python3 tools/build.py all --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_3m_headless.yaml --smoke`: **PASS** (20/20 markers)
- `python3 tools/run_qemu_matrix.py --headless --smoke --all-arch`: **5/5 architectures PASS**
- `python3 tools/abi/syscall_abi.py --check` & `python3 tools/agents/verify.py`: **PASS**
