# Benchmarks

## Operations between CPUs

`tools/bench/run_smp_bench.py` boots the `*_smp_bench` targets and measures system calls,
IPC, thread moves, capability operations, TLB flushes, the start and end of threads and
programs, and what they take in memory, with one CPU and with four. The same QEMU limits as
below apply. `quality/benchmarks/linux/linux_compare.c` measures the same on Linux, and
`tools/bench/run_arch_comparison.py` (with `quality/benchmarks/linux/linux_personality_bench.c`)
compares Bharat-OS Native, Bharat-OS Linux Personality, actual Linux (MMU/MMU-Lite targets),
and RTOS peers such as Zephyr/FreeRTOS/RTEMS (lower-hardware MPU targets) across all 7
architecture + memory-model configurations (`x86_64`, `arm64`, `riscv64` MMU-Full; `arm32` and
`riscv32` MMU-Lite and MPU) on both Windows and Linux, with page faults, waits and moves
between CPUs for each operation. Use `--list` to view the full matrix, filter with
`--arch`, `--memory-model`, or `--config`, or run `tools/bench/prepare_linux_kernels.sh` on
Linux/WSL to fetch Ubuntu Linux kernels into `build/linux-kernels/`. For on-demand CI runs,
trigger the manual `.github/workflows/benchmark-comparison.yml` workflow.
`tools/bench/run_bench_diff.py --against <commit>` measures two versions in turn on the same
machine and fails if an operation became slower.
See `docs/architecture/kernel/smp-performance-baseline.md` and
`docs/architecture/kernel/multi-arch-linux-comparison.md` for the results and what follows from them.

## Response times of real-time programs

`tools/bench/run_response_bench.py` boots the `arm64_*_response_bench` targets, one for each execution mode, with four
CPUs. It measures how soon a program with a real-time priority runs, alone and beside ordinary programs, and how long
the kernel keeps interrupts off, holds spinlocks and stays in the kernel without a thread switch. It also measures what
ticks and messages of other CPUs take from such a program, and how long a program runs on after its budget is used up.
At the end it measures how long such a program waits for a service of lower priority, which step 1 of ADR-062 asks for.
`--urgent-requests` repeats it with `BHARAT_IPC_URGENT_REQUESTS`, and `--caller-pays` with `BHARAT_IPC_CALLER_PAYS` too.
`--count-instructions` repeats it without the noise of the host. `--load-cpus 1` runs the ordinary programs only beside the measured one,
so that the times contain less waiting for other guest CPUs, and `--load-kib` chooses how much memory each of them takes and gives back at a time. The results are in
`docs/architecture/kernel/scheduler/realtime.md` and `docs/reviews/BH-RT-ADMISSION-001D-interference-and-exact-time.md`. They are emulator measurements and no guaranteed worst case.

# HMEM and Tensor benchmark suite

This suite demonstrates reduced **software data movement and object-management
overhead**. QEMU timing is reported only as a same-run software-path indicator;
it is not evidence of physical GPU, NPU, DMA, cache, or memory performance and
must not be compared with Linux without an equivalent controlled implementation.

The benchmark-mode kernel runs a four-buffer baseline against one mapped HMEM
object. Deterministic PASS criteria require equal checksums, three baseline
handoff copies per iteration, and zero HMEM handoff copies/bytes. Instrumentation
is benchmark-local, so production HMEM paths are unchanged. The SDK executable
also compares a physical tensor slice with a metadata-only tensor view.

Certified benchmark targets currently cover x86_64, ARM64, and RISC-V 64 with
four virtual CPUs and 1 GiB RAM. QEMU provides CPU and memory virtualization;
these profiles do **not** declare a real GPU/NPU. Virtual accelerator integration
will be separate evidence when BHCF-P1-003 is implemented.

```bash
python3 tools/bench/run_hmem_bench.py --target \
  delivery/targets/qemu/x86_64_hmem_bench_release.yaml
python3 tools/bench/run_hmem_bench.py --matrix
```

The runner fails on missing targets, build/package failures, timeout, missing or
duplicate telemetry, checksum mismatch, non-zero HMEM handoff copies, or a guest
FAIL. It writes JSON and CSV under `build/bench-results/` by default. Generated
results are evidence artifacts and must not be committed.

Build and run the SDK path independently:

```bash
cmake -S interface/sdk -B build/sdk-bench -DCMAKE_BUILD_TYPE=Release \
  -DBHARAT_SDK_BUILD_BENCHMARKS=ON
cmake --build build/sdk-bench --target bench_hmem_tensor
./build/sdk-bench/bench_hmem_tensor/bench_hmem_tensor 1048576 100
```
