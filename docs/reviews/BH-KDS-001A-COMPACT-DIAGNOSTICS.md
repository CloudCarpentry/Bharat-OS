# BH-KDS-001 PR A — Profile-Aware Diagnostic Storage: Audit & Measurements

## 1. Phase 0 Audit (Baseline `c57977c`)

Inspected the kernel diagnostic and tracing buffers:
- `core/kernel/include/console/console_buffer.h`: fixed `CONSOLE_RING_CAPACITY 1024` (`g_console_ring` = 253,968 B / 248.0 KiB).
- `core/kernel/include/trace/trace.h` & `core/kernel/src/trace/trace.c`: fixed `TRACE_BUFFER_SIZE 1024` per CPU (`g_trace_rings` = 40,976 B / 40.0 KiB per CPU).
- `core/kernel/src/trace/bh_fast_trace.c`: fixed `BH_FAST_TRACE_BUFFER_SIZE 2048` (`g_trace_buffer` = 81,920 B / 80.0 KiB).

Verified via `llvm-nm` that all three symbols (`g_console_ring`, `g_trace_rings`, `g_trace_buffer`) are genuinely linked into both `riscv32_rtos_mpu_small_headless` and `arm64_industrial_monitor_headless`.

## 2. Profile-Aware Configuration

Resolved in `CMakeLists.txt` (overrideable via `-DBHARAT_CONSOLE_RING_CAPACITY=...`, `-DBHARAT_TRACE_BUFFER_SIZE=...`, `-DBHARAT_FAST_TRACE_BUFFER_SIZE=...`, with build-time validation `>= 8` / `>= 32` and C `_Static_assert`):

| Profile Class | `CONSOLE_RING_CAPACITY` | `TRACE_BUFFER_SIZE` (per CPU) | `BH_FAST_TRACE_BUFFER_SIZE` |
|---|---|---|---|
| `RTOS`, `DRONE`, `ROBOT`, `AUTOMOTIVE_ECU` | `64` | `128` | `256` |
| `EDGE`, `MOBILE`, `AUTOMOTIVE_INFOTAINMENT` | `256` | `256` | `512` |
| `DESKTOP`, `DATACENTER`, `NETWORK_APPLIANCE`, others | `1024` (unchanged) | `1024` (unchanged) | `2048` (unchanged) |

## 3. Measured ELF & Memory Savings

### `riscv32_rtos_mpu_small_headless` (1 CPU, `RTOS`, `MPU_ONLY`)

| Metric | Baseline (`c57977c`) | After PR A | Delta |
|---|---|---|---|
| `.bss` total | `1,074,809 B` | `747,129 B` | **`-327,680 B` (`-320.0 KiB`)** |
| `g_console_ring` | `253,968 B` | `15,888 B` | `-238,080 B` (`-232.5 KiB`) |
| `g_trace_buffer` | `81,920 B` | `10,240 B` | `-71,680 B` (`-70.0 KiB`) |
| `g_trace_rings` | `40,976 B` | `5,136 B` | `-35,840 B` (`-35.0 KiB`) |
| Total `.text+.data+.bss` | `1,600,277 B` | `1,272,597 B` | **`-327,680 B` (`-320.0 KiB`)** |

### `arm64_industrial_monitor_headless` (1 CPU, `RTOS`, `MMU_LITE`)

| Metric (from `pack-report.json`) | Baseline (`c57977c`) | After PR A | Delta |
|---|---|---|---|
| Kernel RAM (`kernel_ram_bytes`) | `1,790 KiB` | `1,470 KiB` | **`-320 KiB`** |
| Least RAM (`least_ram_bytes`) | `2,009 KiB` | `1,689 KiB` | **`-320 KiB`** |
| `g_console_ring` | `253,968 B` | `15,888 B` | `-238,080 B` |
| `g_trace_buffer` | `81,920 B` | `10,240 B` | `-71,680 B` |
| `g_trace_rings` | `40,976 B` | `5,136 B` | `-35,840 B` |

## 4. Next Steps (PR B & PR C)

- **PR B**: Optimize `bh_bitmap.c` (byte/word-level scans and range ops) and `bh_id_allocator.c` (bounded circular search without per-slot modulo) with exhaustive/randomized tests and occupancy benchmarks.
- **PR C**: Extend `tools/build/footprint.py` with measured ELF/map `.text`, `.rodata`, `.data`, `.bss`, per-CPU, stack/heap, and boot-module enforcement.
