# BH-BENCH-021 / BH-BENCH-022 / BH-BENCH-023 — Benchmark Matrix Repair and Trustworthy OS Comparison

Status: implementation complete; local verification performed with extracted workspace tools (QEMU 8.2.2, Ubuntu 24.04 cross GCC 13.3.0 + glibc 2.39). The default reference environment (Ubuntu 26.04, QEMU 10.2.1, GCC 15.2.0) and a full Bharat-OS build with Clang/LLD were not available in this workspace. Remaining blockers are listed at the end; no successful result is claimed where execution did not happen.

## Scope

This work package changes benchmark infrastructure, the Linux benchmark application's boot/runtime reporting, target alignment metadata, CMake toolchain selection for the RISC-V 64 Linux personality, workflow inputs, and host tests. It does not change scheduler, priority inheritance, CPU startup, process/thread management, SMP messaging, memory allocation, RT_POOL, DMA, personality syscall semantics, public ABI, drivers, GUI, or RISC-V vector context management. The mandatory PR build matrix is unchanged and the benchmark comparison workflow remains manually triggered (`workflow_dispatch` only).

## WP1 (BH-BENCH-021) — Root Causes and Repairs

### A. RISC-V 64 Bharat Linux personality build failure

**Root cause:** The existing CMake check rejected `__riscv_vector` because the compiler and static libc supplied vector functionality that the current Bharat-OS userspace implementation does not support. Ubuntu 26.04's default GCC 15 defines `__riscv_vector` and may link vector code from static libc even when `-march` is changed; `-march` alone is not proof that static libc is non-vector.

**Repair:** `core/services/core/linux_hello/CMakeLists.txt` now probes a list of candidate compilers (and honours explicit `BHARAT_LINUX_PROGRAM_CC` and `BHARAT_RISCV64_LINUX_CC` overrides, preserving the scalar-toolchain integration added on latest `developer`). For each candidate it:

1. Checks that `-print-file-name=libc.a` resolves to a real static libc file.
2. Preprocesses with the candidate and rejects the candidate if `__riscv_vector` is defined (the mandatory compatibility check is retained, not removed).
3. Skips incompatible candidates with a diagnostic that names Ubuntu 24.04 as the known compatible source, and selects the first compatible candidate.
4. Keeps the target check (`riscv64-linux-gnu`), readelf/objdump discovery, and post-link `tools/bench/riscv_linux_toolchain.py inspect` validation that proves the final ELF has no RVV ISA attribute or vector instructions and is statically linked. `-march=rv64gc -mabi=lp64d` is retained, but it is not treated as proof that static libc is non-vector; the compile-time macro check and final-binary inspection are the evidence.

The comparison runner reuses `resolve_compiler`/`compiler_provenance` from `tools/bench/riscv_linux_toolchain.py`, passes `BHARAT_RISCV64_LINUX_CC` for RISC-V personality builds, records RISC-V toolchain provenance in entries, and renders the toolchain provenance table in the Markdown report.

Verified locally with workspace GCC 13.3.0 (Ubuntu 24.04, no `__riscv_vector`), static libc present:

- CMake configure selects the GCC 13 candidate.
- A synthetic first candidate that defines `__riscv_vector` is skipped with:
  `and its static libc define __riscv_vector; skipping it (Ubuntu 24.04 has a compatible compiler)`
  and CMake selects the next compatible candidate.

A full Bharat-OS kernel/rootfs build and boot with the personality benchmark was not run locally because Clang/LLD are not installed in this workspace. That stage remains `BLOCKED_TOOLCHAIN` locally; the workflow now tries to install the Ubuntu 24.04 non-vector RISC-V 64 GCC 13 toolchain on RISC-V benchmark jobs.

### B. Actual ARM64 Linux zero-byte log and timeout

**Root causes:**

- Ubuntu's `linux-image-*-generic` ARM64 `vmlinuz` file is a **gzip-compressed** kernel. QEMU's `-kernel` loader on `virt` expects a raw ARM64 Linux Image with the `ARMd` (`ARM\x64`) magic at offset `0x38`. Loading the gzip file made QEMU exit before the guest console started, so the captured serial log was zero bytes. This was an image-format/loading failure, not a slow benchmark.
- The actual Linux configuration also used `virt,gic-version=3` and 512 MiB while Bharat Native/Linux personality used `virt,gic-version=2` and 1024 MiB (see WP2).

**Repair:**

- Added `tools/bench/linux_kernel_image.py` to detect and validate kernel formats (`x86_64-bzimage`, `arm64-image`, `arm64-gzip/xz/zstd`, `riscv64-image` PE/COFF with `RSC\x05`, `riscv64-gzip/xz/zstd`, `arm32-zimage`) and normalize compressed kernels to the bootable raw format. Invalid or wrong-format images are classified `BLOCKED_IMAGE`.
- `tools/bench/prepare_linux_kernels.sh` now supports `--spec` pinned kernels, downloads the exact package/version, normalizes the image, records format/version/SHA-256/status in the manifest, and verifies normalized hashes against the pinned specification. Existing images are checked against the pinned SHA-256; a mismatch is `BLOCKED_IMAGE`.
- Actual ARM64 Linux is launched with aligned `virt,gic-version=2`, `cortex-a72`, 1024 MiB, 4 CPUs, `console=ttyAMA0 earlycon=pl011,0x9000000 quiet mitigations=off rdinit=/init`, and an initramfs whose `/init` prints completion markers.
- `quality/benchmarks/linux/linux_personality_bench.c` prints machine-readable runtime evidence before benchmarking:
  `LINUX_BENCH_BOOT: start` and
  `LINUX_BENCH_SYS: kernel=<release> machine=<machine> cpus_online=<n> batches=21 singles=1000 slow_batch_ops=100`.
- The runner separates **boot timeout** (until `LINUX_BENCH_BOOT` / runtime marker) from **benchmark timeout** (after boot). Boot timeout is `TIMEOUT` with `boot` stage failed; benchmark timeout is `TIMEOUT` with `boot` passed and `benchmark` failed. A booted kernel must match the pinned manifest kernel version and observed online CPUs must match the requested count before the benchmark can PASS.

**Verified result (local QEMU 8.2.2, 2-vCPU TCG host):** ARM64 actual Linux booted in 13.4 s, reported runtime `kernel=6.8.0-163-generic machine=aarch64 cpus_online=4`, completed 27/27 expected metrics, and finished in 375.1 s benchmark time. Status: `PASS` with `--strict` exit code 0. Raw serial log: [actual-linux-arm64-mmu-full.log.txt](evidence/BH-BENCH-021-023/actual-linux-arm64-mmu-full.log.txt).

### C. Actual RISC-V 64 Linux OpenSBI-only timeout

**Root cause:** Ubuntu's RISC-V 64 `vmlinuz` is a PE/COFF Linux Image with `RSC\x05` at offset `0x38`. Previously the boot path did not validate/normalize this format for the pinned image and did not provide the required early console/init handoff configuration consistently, so execution stopped after OpenSBI output with no Linux or benchmark markers. This was an image/firmware/early-console boot failure, not a benchmark timeout.

**Repair:**

- The normalizer detects the PE/COFF RISC-V Linux Image format and validates it before QEMU. Gzip/xz/zstd wrappers are normalized to a bootable image; invalid images are `BLOCKED_IMAGE`.
- Actual RISC-V 64 Linux is launched on `virt` with `rv64`, 4 CPUs, OpenSBI firmware, `earlycon=sbi`, `console=ttyS0`, `rdinit=/init`, and the same `/init` completion markers. The runner records the firmware string observed from the boot (`OpenSBI v1.3` with the local QEMU 8.2.2; the reference environment uses OpenSBI v1.8).
- Boot and benchmark stages are classified separately exactly as for ARM64. Runtime verification checks `kernel=7.0.0-43-generic`, `machine=riscv64`, and `cpus_online=4`.

**Verified result (local QEMU 8.2.2, 2-vCPU TCG host):** RISC-V 64 actual Linux booted in 6.5 s, reported runtime `kernel=7.0.0-43-generic machine=riscv64 cpus_online=4`, completed 27/27 expected metrics, and finished in 181.3 s benchmark time. Status: `PASS` with `--strict` exit code 0. Raw serial log (NUL byte from the OpenSBI banner removed): [actual-linux-riscv64-mmu-full.log.txt](evidence/BH-BENCH-021-023/actual-linux-riscv64-mmu-full.log.txt).

### Pinned reference kernels

`tools/bench/reference_kernels.json` pins the reference kernel package, version, and normalized SHA-256 for x86_64, arm64, riscv64, and arm32. The comparison runner enforces that the manifest kernel matches the pinned specification; it rejects a new or changed version instead of silently selecting it during historical comparisons. The local manifest was verified against the pinned specification, and a deliberately altered pinned SHA-256 produced `BLOCKED_IMAGE: normalized sha256 mismatch` without a silent fallback.

## WP2 (BH-BENCH-022) — Aligned, Reproducible Configurations

Corrected configurations from the runner's configuration table (all seven matrix entries are recorded):

| Config | Profile | Bharat memory model | Peer memory model | Board | Native machine / CPU / RAM / CPUs | Linux personality machine / CPU / RAM / CPUs | Actual peer machine / CPU / RAM / CPUs | Alignment |
|---|---|---|---|---|---|---|---|---|
| `x86_64-mmu-full` | gp | `mmu-full` | `linux-mmu` | `qemu-virt-x86_64` | `q35 / max / 512M / 4` | `q35 / max / 512M / 4` | `q35 / max / 512M / 4` | ALIGNED |
| `arm64-mmu-full` | gp | `mmu-full` | `linux-mmu` | `qemu-virt-arm64` | `virt,gic-version=2 / cortex-a72 / 1024M / 4` | `virt,gic-version=2 / cortex-a72 / 1024M / 4` | `virt,gic-version=2 / cortex-a72 / 1024M / 4` | ALIGNED |
| `riscv64-mmu-full` | gp | `mmu-full` | `linux-mmu` | `virt` | `virt / rv64 / 512M / 4` | `virt / rv64 / 512M / 4` | `virt / rv64 / 512M / 4` | ALIGNED |
| `arm32-mmu-lite` | mix | `mmu-lite` | `linux-mmu` | `qemu-virt-arm32` | `virt / cortex-a15 / 512M / 4` | `virt / cortex-a15 / 512M / 4` | `virt / cortex-a15 / 512M / 4` | ALIGNED |
| `arm32-mpu` | rt | `mpu` | `rtos-native` | `mps3-an536` | `mps3-an536 / cortex-r52 / 256M / 2` | not configured | `mps3-an536 / cortex-r52 / 256M / 2` | ALIGNED |
| `riscv32-mmu-lite` | mix | `mmu-lite` | `linux-mmu` | `qemu-virt-riscv32` | `virt / rv32 / 512M / 4` | not configured | `virt / rv32 / 512M / 4` | ALIGNED |
| `riscv32-mpu` | rt | `mpu` | `rtos-native` | `virt` | `virt / rv32 / 256M / 4` | not configured | `virt / rv32 / 256M / 4` | ALIGNED |

Key alignment changes:

- ARM64 actual Linux now uses `virt,gic-version=2`, `cortex-a72`, 1024 MiB, and 4 CPUs, matching Bharat Native and the Linux personality. The old `gic-version=3` / 512 MiB mismatch is gone.
- x86_64 target configuration gains `cpu: max` so native, personality, and actual Linux use the same CPU model.
- Actual peer Linux is labelled `linux-mmu`, never Bharat-OS `MMU-Lite`/`mmu-lite`. The report states explicitly that standard Linux uses its own MMU/memory model and that native operations with different semantics are analogous, not identical.
- Configuration alignment is computed per field, so a future mismatch is reported as a difference rather than hidden.

Per-phase metadata recorded by the runner (`collect_phase_metadata`) includes: architecture, memory model (Bharat and peer, with note), execution profile, board and QEMU machine, CPU model and ISA extensions, requested and observed CPU count, guest RAM, interrupt controller, firmware identity, QEMU version, OS release/runtime kernel, compiler and libc versions, kernel format/version/SHA-256, benchmark application SHA-256, workload and iteration counts, and configuration alignment. Actual Linux runtime evidence is parsed from `LINUX_BENCH_SYS`; the booted kernel version is checked against the pinned manifest version prefix, and observed online CPUs are checked against the requested CPU count.

## Before / After Execution Matrix

Before column describes the reported failures from the task/reference run and earlier local reproduction; After column records only what was actually observed in this workspace.

| Case / stage | Before | After (local verification) | Evidence / note |
|---|---|---|---|
| RISC-V 64 Linux personality build | `FAIL_BUILD`: vector compiler/static libc rejected by CMake | Toolchain probing verified: GCC 13 selected, vector candidate rejected; full Bharat build `BLOCKED_TOOLCHAIN` locally (no Clang/LLD) | CMake configure test with workspace GCC 13.3.0; workflow installs Ubuntu 24.04 non-vector GCC 13 candidate on CI |
| Actual ARM64 Linux image | Timeout after 300 s with zero-byte serial log | Image stage `PASS`: gzip kernel normalized to raw ARM64 Image (`ARMd` magic) | `linux_kernel_image.py validate`; pinned SHA-256 matches `ee556360...716ab2` |
| Actual ARM64 Linux boot | No boot markers | Boot stage `PASS`: 13.413 s; runtime `kernel=6.8.0-163-generic machine=aarch64 cpus_online=4` | Raw log in evidence folder |
| Actual ARM64 Linux benchmark | Timed out; no metrics | Benchmark stage `PASS`: 375.066 s; 27/27 metrics; completion marker; strict exit 0 | Run with `--boot-timeout 120 --timeout 750` on a 2-vCPU TCG host |
| Actual RISC-V 64 Linux image | OpenSBI only; no Linux markers | Image stage `PASS`: PE/COFF RISC-V Image (`RSC05` magic) validated | Pinned SHA-256 matches `ceedf027...a25fa` |
| Actual RISC-V 64 Linux boot | OpenSBI output only | Boot stage `PASS`: 6.522 s; runtime `kernel=7.0.0-43-generic machine=riscv64 cpus_online=4` | Raw log in evidence folder |
| Actual RISC-V 64 Linux benchmark | Timed out; no benchmark markers | Benchmark stage `PASS`: 181.286 s; 27/27 metrics; completion marker; strict exit 0 | Run with `--boot-timeout 120 --timeout 750` on a 2-vCPU TCG host |
| x86_64 actual Linux | Not rerun here | Host regression tests `PASS`; config aligned (`q35 / max / 512M / 4`); full actual benchmark `NOT_RUN` locally | Pinned x86_64 kernel manifest recorded; CI will execute |
| ARM32 MMU-Lite actual Linux | Not rerun here | Host regression tests `PASS`; config aligned (`virt / cortex-a15 / 512M / 4`); full actual benchmark `NOT_RUN` locally | ARM32 cross compiler not installed locally; CI will execute |
| ARM32 / RISC-V 32 MPU RTOS | Missing RTOS images | `UNSUPPORTED` for conventional Linux / `BLOCKED_IMAGE` for missing RTOS image; host tests cover classification | No RTOS images present in workspace |
| RISC-V 32 MMU-Lite Linux | No standard Linux peer | `UNSUPPORTED` by design; host tests cover classification | No Linux kernel for this peer |

## Actual Benchmark Logs and Summaries

Raw serial logs retained with this review:

- [ARM64 actual Linux serial log](evidence/BH-BENCH-021-023/actual-linux-arm64-mmu-full.log.txt) — 92 lines; includes `LINUX_BENCH_BOOT: start`, `LINUX_BENCH_SYS: kernel=6.8.0-163-generic machine=aarch64 cpus_online=4 batches=21 singles=1000 slow_batch_ops=100`, 27 `LINUX_BENCH:` metric lines, and `LINUX_BENCH: DONE`.
- [RISC-V 64 actual Linux serial log](evidence/BH-BENCH-021-023/actual-linux-riscv64-mmu-full.log.txt) — 141 lines; includes OpenSBI banner, `LINUX_BENCH_BOOT: start`, `LINUX_BENCH_SYS: kernel=7.0.0-43-generic machine=riscv64 cpus_online=4 batches=21 singles=1000 slow_batch_ops=100`, 27 `LINUX_BENCH:` metric lines, and `LINUX_BENCH: DONE`.

Key metrics from the retained runs (microseconds, single boot, TCG; compare within architecture, not across ISAs):

| Metric | ARM64 (`6.8.0-163-generic`) | RISC-V 64 (`7.0.0-43-generic`) |
|---|---:|---:|
| `yield` | 127.46 | 5.76 |
| `syscall.getpid` | 98.64 | 2.32 |
| `syscall.clock_gettime` | 0.46 | 0.33 |
| `pipe_round_trip` | 2381.84 | 589.44 |
| `pipe_round_trip.programs` | 1269.19 | 936.64 |
| `signal_to_itself` | 2338.71 | 34.10 |
| `signal_round_trip.programs` | 1468.42 | 992.82 |
| `mmap_touch_munmap` | 1360.40 | 559.64 |
| `fork_exec_exit_wait` | 36843.01 | 23244.84 |
| `fork_exit_wait.own_16mib_written` | 960772.77 | 643785.02 |
| `parallel_ipc.threads_4` | 262085.25 | 75181.46 |
| `compute_and_call.threads_4` | 8998.00 | 618651.70 |
| `thread_start_and_join` | 8752.71 | 1352.06 |
| `mmap_beside_3_polling_threads` | 1100.80 | 971.35 |
| `mmap_beside_3_reading_threads` | 1408.55 | 915.03 |

Both runs completed all 27 expected metrics. A completion marker or a subset of metrics is not enough for PASS: the runner requires the completion marker, every expected metric, boot/runtime evidence, and (for actual Linux) matching pinned kernel version and online CPU count.

Commands used for the local evidence runs:

```sh
export PATH="$PWD/build/host-tools/bin:$PATH" PYTHONPATH="$PWD/build/host-tools/pylib"
python3 tools/bench/run_arch_comparison.py --phase actual-linux \
  --config arm64-mmu-full --boots 1 --timeout 750 --boot-timeout 120 \
  --kernel-spec tools/bench/reference_kernels.json \
  --output-dir build/bench-test/arm64 --strict
python3 tools/bench/run_arch_comparison.py --phase actual-linux \
  --config riscv64-mmu-full --boots 1 --timeout 750 --boot-timeout 120 \
  --kernel-spec tools/bench/reference_kernels.json \
  --output-dir build/bench-test/riscv64 --strict
```

The 750 s benchmark timeout and 120 s boot timeout are local TCG allowance after fixing the image/console causes, not the repair itself. The workflow's default benchmark timeout remains 300 s and its new `boot_timeout` defaults to 120 s; if a future run exceeds the benchmark timeout it is reported honestly as `TIMEOUT` with the boot stage already passed, rather than masked as PASS or a boot failure.

## WP3 (BH-BENCH-023) — Honest Status and Reporting

`tools/bench/run_arch_comparison.py` now provides:

- **Report-only mode** (`--report-only`, default) and **strict mode** (`--strict`). Both write JSON and Markdown reports and retain logs. Strict mode exits non-zero when any required comparison in the requested phase has a failure, timeout, or missing required evidence; report-only always exits zero. Unit tests cover both exit codes.
- **Status vocabulary:** `PASS`, `FAIL_BUILD`, `FAIL_BOOT`, `FAIL_BENCHMARK`, `TIMEOUT`, `BLOCKED_TOOLCHAIN`, `BLOCKED_IMAGE`, `UNSUPPORTED`, `NOT_RUN`, `PARTIAL`.
- **Separate stages per entry:** `image`, `build`, `boot`, and `benchmark`. Each stage records status and detail. A QEMU start or partial metric output cannot produce PASS.
- **Validation:** completion marker required, all expected metrics required, boot marker/runtime marker required for actual Linux, pinned kernel version and observed online CPU count required, and required boot count respected (boot results are aggregated per boot).
- **Merge safeguards:** merging per-configuration reports rejects duplicate entries for the same config/phase, mismatched commit, QEMU version, environment, pinned reference specification, conflicting toolchain versions, missing metadata, and stale reports (default maximum age 24 hours, configurable). Different architecture toolchains are merged and recorded rather than falsely rejected, but conflicting versions of the same toolchain are rejected.
- **Markdown:** cells escape pipe characters (including RTOS failure messages), the execution matrix uses short status codes, and extended diagnostic evidence is in a separate section with accessible log references and per-stage details. Configuration comparison and kernel provenance tables are generated from metadata.
- **Qualification/footprint reuse:** existing `run_smp_bench.py`, `run_bench_diff.py`, `run_linux_compare.py`, and qualification/footprint report structures are retained; legacy report keys and function names remain compatible.

Verified locally:

- `--strict` actual Linux runs for arm64 and riscv64 returned exit code 0 and retained JSON/Markdown/logs.
- Merging those two reports with `--phase report --check-phase actual-linux --strict` produced a report and exited 1 only because the other five matrix configs were not included in the synthetic merge; with `--report-only` the same merge exited 0. This confirms strict missing-evidence detection and report-only behavior.
- A pinned-spec SHA mismatch produced `BLOCKED_IMAGE` in the manifest; invalid kernel formats are rejected by `linux_kernel_image.py` (covered by tests).

### Workflow

`.github/workflows/benchmark-comparison.yml` preserves manual `workflow_dispatch` triggering only. Added inputs `boot_timeout` and `mode` (`report-only` default, or `strict`), passes `--kernel-spec tools/bench/reference_kernels.json` to preparation and benchmark runs, passes the mode flag, and passes `--check-phase` to aggregate strict validation so single-phase runs require only those phases. Artifacts upload with `if: always()` so reports and logs are retained even when strict fails. A RISC-V job step attempts to install the Ubuntu 24.04 non-vector GCC 13 cross toolchain when the default compiler defines `__riscv_vector`; if unavailable, the runner reports `BLOCKED_TOOLCHAIN` rather than removing the compatibility check. No scheduled trigger was added.

## Test Results

Host tests:

```text
PYTHONPATH=build/host-tools/pylib python3 -m unittest \
  quality.tests.tools.test_bench_comparison quality.tests.tools.test_smp_bench
Ran 39 tests in 1.792s
OK

PYTHONPATH=build/host-tools/pylib:$PWD python3 -m pytest \
  quality/tests/tools/test_riscv_linux_toolchain.py -q
4 passed in 0.34s
```

The upstream scalar-toolchain tests from latest `developer` (`#1396`) were rerun after integrating this work and passed.

Focused coverage added/extended in `quality/tests/tools/test_bench_comparison.py`:

- Vector-toolchain incompatibility and missing toolchain classification.
- Missing reference image and invalid kernel-image format (`BLOCKED_IMAGE`).
- Kernel format detection for x86 bzImage, ARM64 raw/gzip, RISC-V PE/COFF, ARM32 zImage.
- QEMU early exit versus boot/benchmark timeout classification.
- Missing completion markers and incomplete benchmark metrics.
- Runtime kernel/online-CPU verification.
- Pinned reference kernel rejection of new/changed versions.
- Incompatible report metadata, duplicate entries, conflicting toolchain versions, and stale reports on merge.
- Markdown pipe escaping, short status codes, configuration comparison, and peer Linux not labelled Bharat MMU-Lite.
- Strict versus report-only exit status.
- Manual comparison workflow inputs (including `boot_timeout`/`mode` preserved; no scheduled trigger).

Additional local checks:

- `python3 -m py_compile` on the changed Python files: OK.
- `git diff --check`: OK.
- CMake configure probe (with merged upstream scalar validation): selected compatible GCC 13 wrapper; skipped a synthetic vector compiler (`gcc-13` defining `__riscv_vector`) with the Ubuntu 24.04 diagnostic and selected the next compatible candidate; found required readelf/objdump tools.
- `prepare_linux_kernels.sh --spec` on existing pinned image: OK; altered pinned SHA: `BLOCKED_IMAGE: normalized sha256 mismatch`.
- Workflow YAML parses with PyYAML and exposes the expected manual inputs.

## Integration Note

The work was rebased onto latest `developer` (`24320047`, after `#1396` scalar RV64 toolchain and `#1392`/`#1394` qualification/footprint reporting) and preserves the upstream imports, `BHARAT_RISCV64_LINUX_CC` build environment handoff, `-march=rv64gc -mabi=lp64d` flags, post-link scalar validation, and toolchain provenance reporting. The full ARM64/RISC-V actual Linux serial logs in the evidence folder were captured with the repaired runner before that rebase (local base `106f46db`); after the rebase the host tests, scalar-toolchain tests, CMake configure probe, and kernel/format checks were rerun. The raw logs are runtime evidence only and are not inputs to strict merge validation.

## Remaining Blockers

1. **Reference environment unavailable locally:** Ubuntu 26.04, QEMU 10.2.1, GCC 15.2.0, and OpenSBI v1.8 were not available. Local execution used extracted Ubuntu 24.04 packages (QEMU 8.2.2, GCC 13.3.0, glibc 2.39, OpenSBI v1.3). CI must run the reference environment to confirm exact versions and any performance differences.
2. **Bharat-OS full build unavailable locally:** Clang/LLD are not installed in this workspace, so the RISC-V 64 Bharat Linux personality executable could not be built and booted end-to-end. CMake toolchain selection and vector rejection were verified with configure probes; the full build/boot remains to be confirmed in CI or an environment with the Bharat toolchain.
3. **x86_64 and ARM32 actual Linux full benchmarks not run locally:** Host regression tests pass and configurations/kernel pins are aligned, but full actual Linux benchmark execution was not performed in this workspace; these remain to be run in CI. This report does not claim a PASS for them.
4. **RTOS images absent:** MPU RTOS comparisons remain `BLOCKED_IMAGE`/`UNSUPPORTED` until images are supplied; no RTOS peer was fabricated.
5. **Local tool wrappers are uncommitted:** Workspace-extracted tools live under gitignored `build/host-tools`; no tool binaries or credentials were added to the repository. Reproduction outside this workspace requires installing those tools or using the reference CI environment.
