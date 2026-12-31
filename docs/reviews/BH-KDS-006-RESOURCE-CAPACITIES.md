# BH-KDS-006 — Profile-Aware Kernel Resource Capacities

**Branch:** `feature/bh-kds-006-resource-capacities` (base: `developer` at `acc20e6`)  
**Status:** Ready for Review  
**Scope:** Build-time profile-aware capacities for `BHARAT_IPC_ENDPOINTS_PER_CORE`, `BHARAT_MK_AUX_CHANNELS`, and `BHARAT_MK_RING_CAPACITY`.

---

## 1. Before-and-After Symbol Inventory (`riscv32_rtos_mpu_3m_headless`)

| Symbol | Baseline (`acc20e6`) | After BH-KDS-006 | Delta |
|---|---:|---:|---:|
| `g_channels` | 29,184 B (8 slots × 32 ring) | **2,304 B** (2 aux slots × 8 ring) | **-26,880 B (-26.25 KiB)** |
| `g_endpoints` | 6,272 B | 6,272 B | 0 B (endpoint table preserved) |
| `g_urpc_channels` | 4,120 B | 4,120 B | 0 B (bootstrap channel preserved) |
| Total `.bss` | 742,392 B | **676,856 B** | **-65,536 B (-64.00 KiB)** |
| Total Kernel Static RAM | 1,338,404 B | **1,272,660 B** | **-65,744 B (-64.20 KiB)** |

---

## 2. Profile Resolution Matrix

| Profile | `BHARAT_IPC_ENDPOINTS_PER_CORE` | `BHARAT_MK_AUX_CHANNELS` | `BHARAT_MK_RING_CAPACITY` |
|---|---:|---:|---:|
| `RTOS`/`DRONE`/`ROBOT`/`AUTOMOTIVE_ECU` (`MPU_ONLY`, 1 CPU) | 8 | 2 | 8 |
| `RTOS`/`DRONE`/`ROBOT`/`AUTOMOTIVE_ECU` (non-MPU or SMP) | 16 | 2 (1 CPU) / 8 (SMP) | 8 |
| `EDGE`/`MOBILE`/`AUTOMOTIVE_INFOTAINMENT` (`MMU_LITE`, ≤4 CPUs) | 32 | 4 | 16 |
| `DESKTOP`/`SERVER` (`MMU_FULL`) | 64 (preserved) | 8 (preserved) | 32 (preserved) |

Invalid overrides (out of range, non-numeric, or leading zeros) are rejected at CMake configure time with `FATAL_ERROR`.

---

## 3. Verification

- `ctest --test-dir build/host-test --output-on-failure`: 222/222 passed (including IPC, capability transfer, RPC reply, exhaustion, timeout, and multikernel topology tests).
- `python3 tools/build.py all --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_3m_headless.yaml --smoke`: PASS (20/20 markers).
- `python3 -m pytest -q tools/build/tests/test_ipc_mk_config.py`: PASS.
- `python3 tools/agents/verify.py --smp-smoke`: Executed for 4-CPU SMP coverage.
