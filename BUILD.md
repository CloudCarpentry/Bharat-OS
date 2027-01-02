<p align="center">
  <img src="delivery/assets/branding/banner.png" alt="Bharat-OS: the B logo with a processor in it, the words Verified. Sovereign. Open., and Anku, the elephant mascot" width="100%" />
</p>

# Bharat-OS Build, Package, Run, and Debug Guide

This document is the **single user guide** for using Bharat-OS build tooling on:

- Windows (PowerShell)
- WSL/Linux
- macOS

It covers:

- what to install,
- how `build.ps1` / `build.sh` work,
- how to build/package/run/debug,
- QEMU workflows,
- board flashing workflows,
- preset command recipes (especially headless).

---

## First run and evidence

On Linux/WSL, use the maintained environment setup script, which includes architecture-specific tools (including ARM QEMU and OpenSBI):

```bash
bash tools/environment/setup.sh
./nirmaan doctor
./nirmaan build desktop-x86_64 --interactive --gui
```

The `desktop-x86_64` shortcut is the GUI target. For headless smoke use `./nirmaan build --target-yaml delivery/targets/qemu/x86_64_desktop_headless.yaml --smoke`. On Windows use the PowerShell wrapper and prerequisites below.

### Verification coverage

| Gate | Scope |
|---|---|
| [PR-fast targets](quality/ci/pr-fast-targets.yaml) | Five standard architecture targets, x86_64/ARM64/ARM32 Linux targets, x86_64 AI demo, compact RV32, all targets with required time budgets, including both conveyors with budgets, x86_64 GUI |
| [Gate 1 workflow](.github/workflows/gate1-pr-fast.yml) | Host/contract checks and guest screen/input acceptance |
| Wider qualification | SMP, failed CPU, MMU-Lite (including 64-bit), MPU/PMP and feature-specific gates |

Check individual gate evidence rather than claiming all profiles passed from a single build. Emulation does not qualify physical timing or hardware isolation.

### Compose a product

![Compute capability tiers](docs/assets/architecture/heterogeneous-compute-tiers.svg)

The H0–H4 tiers in the [compute architecture](docs/architecture/compute/heterogeneous-compute-architecture.md) are design categories, not CLI flags. Choose target YAML, board, memory protection, GP/RT/MIX, personality and supported pack components independently; only qualified accelerator backends may be enabled. Smaller profiles must not carry unused service and memory overhead.

### Indigenous RISC-V targets (C-DAC ARIES v3.0 / THEJAS32 & SHAKTI)

![Indigenous RISC-V platform composition](docs/assets/architecture/indigenous-riscv-platforms.svg)

For **C-DAC ARIES v3.0 (THEJAS32 RV32IM, 250 KiB SRAM)**, configure with `-DBHARAT_TARGET_BOARD=aries_v3 -DBHARAT_DEVICE_PROFILE=MICRO -DBHARAT_ISA_BASELINE=RV32IM -DBHARAT_PROFILE_NONE=ON` and validate via `tools/board/isa_validator.py` and `tools/board/package_aries.py` (see [platform/boards/aries_v3/FLASHING.md](platform/boards/aries_v3/FLASHING.md)). For **IIT Madras SHAKTI (RV64)**, use the `riscv64-shakti-{e,c,i}-debug` presets and `tools/shakti/` wrappers.

Regenerate documentation from the maturity registry after changing its evidence or status:

```bash
python3 tools/docs/render_maturity.py --write
python3 tools/docs/render_maturity.py --check
```

## Nirmaan CLI

We provide the `nirmaan` Developer CLI as the primary, high-productivity interface for managing builds, environment configurations, and target verification.

### Basic commands

```bash
# Check the environment
./nirmaan doctor

# List available shortcut targets
./nirmaan targets

# Build the desktop-x86_64 target with specific modes
./nirmaan build desktop-x86_64 --mode development
./nirmaan build desktop-x86_64 --mode release

# Run the target
./nirmaan run desktop-x86_64
```

```powershell
# For Windows users:
nirmaan.bat doctor
.\nirmaan.ps1 doctor
```

### Full Bootable Desktop GUI in QEMU (x86_64, ARM64, RISC-V 64)

Three dedicated 4-CPU SMP desktop GUI target profiles boot the full windowed Bharat-OS desktop (`display_broker`, `input_service`, `gui_showcase` shell/taskbar, and the native `terminal`, `monitor`, `notes`, `uptime`, and `pictures` applications) in QEMU:

| Shortcut | Architecture | Target YAML | Display / Input |
|---|---|---|---|
| `desktop-x86_64-full-gui` | `x86_64` | `delivery/targets/qemu/x86_64_desktop_full_gui.yaml` | Standard VGA / VirtIO-GPU (`1024x768`), VirtIO keyboard + tablet + multitouch |
| `desktop-arm64-full-gui` | `arm64` | `delivery/targets/qemu/arm64_desktop_full_gui.yaml` | `bochs-display` (`1024x768`), VirtIO keyboard + tablet + multitouch |
| `desktop-riscv64-full-gui` | `riscv64` | `delivery/targets/qemu/riscv64_desktop_full_gui.yaml` | `bochs-display` (`1024x768`), VirtIO keyboard + tablet + multitouch |

Build and launch an interactive QEMU GUI window locally:

```powershell
# Windows PowerShell
.\nirmaan.ps1 build desktop-x86_64-full-gui --interactive --gui
.\nirmaan.ps1 build desktop-arm64-full-gui --interactive --gui
.\nirmaan.ps1 build desktop-riscv64-full-gui --interactive --gui
```

```bash
# Linux / WSL / macOS
./nirmaan build desktop-x86_64-full-gui --interactive --gui
./nirmaan build desktop-arm64-full-gui --interactive --gui
./nirmaan build desktop-riscv64-full-gui --interactive --gui
```

Run automated headless real-pixel and input verification for all three architectures:

```bash
python3 tools/test/qemu_gui_smoke.py --input --target delivery/targets/qemu/x86_64_desktop_full_gui.yaml
python3 tools/test/qemu_gui_smoke.py --input --target delivery/targets/qemu/arm64_desktop_full_gui.yaml
python3 tools/test/qemu_gui_smoke.py --input --target delivery/targets/qemu/riscv64_desktop_full_gui.yaml
```

To compile once and launch or relaunch without recompiling, use `build --build-only` followed by
`run --interactive --gui`. `run` packages the existing build output before starting QEMU. To package
a target separately, `package --target` invokes the target packager and propagates its result.

```powershell
# Windows PowerShell
.\nirmaan.ps1 build desktop-x86_64-full-gui --build-only
.\nirmaan.ps1 run desktop-x86_64-full-gui --interactive --gui
.\nirmaan.ps1 build desktop-arm64-full-gui --build-only
.\nirmaan.ps1 run desktop-arm64-full-gui --interactive --gui
.\nirmaan.ps1 build desktop-riscv64-full-gui --build-only
.\nirmaan.ps1 run desktop-riscv64-full-gui --interactive --gui
```

```bash
# Linux / WSL
./nirmaan build desktop-x86_64-full-gui --build-only
./nirmaan run desktop-x86_64-full-gui --interactive --gui
./nirmaan build desktop-arm64-full-gui --build-only
./nirmaan run desktop-arm64-full-gui --interactive --gui
./nirmaan build desktop-riscv64-full-gui --build-only
./nirmaan run desktop-riscv64-full-gui --interactive --gui
```

### Native Mobile OS in QEMU (x86_64, ARM64, RISC-V 64)

The goal of Bharat Mobile OS is a **pure Bharat-OS smartphone environment** — not Android running on Bharat-OS and not a desktop simply resized to a phone-shaped window. For the complete step-by-step guide, headless targets, and runtime details, see the dedicated **[Native Bharat Mobile OS Build and Run Guide](docs/dev/build/BUILD_MOBILE.md)**.

| Architecture | Target YAML | Display / Input |
|---|---|---|
| `x86_64` | `delivery/targets/qemu/x86_64_mobile_gui.yaml` | `bochs-display` (`480x800` portrait), VirtIO keyboard + tablet + multitouch |
| `arm64` | `delivery/targets/qemu/arm64_mobile_gui.yaml` | `bochs-display` (`480x800` portrait), VirtIO keyboard + tablet + multitouch |
| `riscv64` | `delivery/targets/qemu/riscv64_mobile_gui.yaml` | `bochs-display` (`480x800` portrait), VirtIO keyboard + tablet + multitouch |

Build, package, and launch Native Mobile OS in an interactive QEMU window (`x86_64` recommended for x86_64 laptops):

```powershell
# Windows PowerShell
.\nirmaan.ps1 build --target-yaml delivery/targets/qemu/x86_64_mobile_gui.yaml --interactive --gui
.\nirmaan.ps1 build --target-yaml delivery/targets/qemu/arm64_mobile_gui.yaml --interactive --gui
.\nirmaan.ps1 build --target-yaml delivery/targets/qemu/riscv64_mobile_gui.yaml --interactive --gui

# Relaunch without rebuilding
.\nirmaan.ps1 run --target-yaml delivery/targets/qemu/x86_64_mobile_gui.yaml --interactive --gui

# Launch with four virtual CPU cores
.\nirmaan.ps1 run --target-yaml delivery/targets/qemu/x86_64_mobile_gui.yaml --interactive --gui --cpus 4
```

```bash
# Linux / WSL / macOS
./nirmaan build --target-yaml delivery/targets/qemu/x86_64_mobile_gui.yaml --interactive --gui
./nirmaan build --target-yaml delivery/targets/qemu/arm64_mobile_gui.yaml --interactive --gui
./nirmaan build --target-yaml delivery/targets/qemu/riscv64_mobile_gui.yaml --interactive --gui

# Relaunch without rebuilding / with four virtual CPU cores
./nirmaan run --target-yaml delivery/targets/qemu/x86_64_mobile_gui.yaml --interactive --gui
./nirmaan run --target-yaml delivery/targets/qemu/x86_64_mobile_gui.yaml --interactive --gui --cpus 4
```

Run automated headless real-pixel and touch/click verification for the native mobile GUI targets:

```bash
python3 tools/test/qemu_gui_smoke.py --target delivery/targets/qemu/x86_64_mobile_gui.yaml --input --click 55 230
python3 tools/test/qemu_gui_smoke.py --target delivery/targets/qemu/arm64_mobile_gui.yaml --input --click 55 230
python3 tools/test/qemu_gui_smoke.py --target delivery/targets/qemu/riscv64_mobile_gui.yaml --input --click 55 230
```

## Footprint Report Comparison

The package stage writes a `manifests/footprint-report.json` containing the
measured ELF plus normalized build configuration metadata. Compare two reports
without thresholds to inspect deltas, or provide explicit growth limits to
enforce them:

```bash
# Report-only comparison (no budget is implied)
python3 -m tools.build.footprint_comparison \
  --baseline path/to/baseline/footprint-report.json \
  --candidate path/to/candidate/footprint-report.json

# Use only product-approved limits; no defaults or production budgets are set here
python3 -m tools.build.footprint_comparison \
  --baseline path/to/baseline/footprint-report.json \
  --candidate path/to/candidate/footprint-report.json \
  --max-text-growth "$APPROVED_TEXT_GROWTH_BYTES" \
  --max-bss-growth "$APPROVED_BSS_GROWTH_BYTES" --format json
```

The comparison checks the target configuration before measuring deltas.
Without thresholds the result is labeled `REPORT_ONLY`; incompatible or
incomplete reports are `BLOCKED`, and exceeded limits are `FAIL`. This is a
developer-invoked workflow, not a mandatory build matrix or PR gate.

### Compare isolated baseline and candidate builds

For a genuine revision-to-revision comparison, the build helper creates
detached worktrees and separate build directories; it does not reset or build
inside the active checkout. It writes deterministic JSON and Markdown plus
per-revision build logs to a new or empty output directory:

```bash
python3 -m tools.build.compare_build_revisions \
  --baseline-revision <BASE_COMMIT> \
  --candidate-revision <CANDIDATE_COMMIT> \
  --target riscv32_rtos_mpu_small_headless \
  --output-dir build/product-regression-report \
  --smoke
```

The initially supported targets are `riscv32_rtos_mpu_small_headless` and
`x86_64_desktop_gui`. Omit `--smoke` to build and package both revisions
without launching QEMU; that result explicitly says `NOT_RUN`. Optional
`--max-*-growth` arguments pass approved thresholds to the existing comparator.
Omitting them keeps growth informational (`REPORT_ONLY`). The command rejects
identical revisions, missing/stale ELF evidence, mismatched configurations,
and incomplete reports. It records exact revisions, report and run-manifest
digests normalized to ignore temporary worktree paths, plus artifact SHA-256.

The `tools/build/product_resource_report.py` command can also summarize an
already generated footprint report and run manifest without building:

```bash
python3 -m tools.build.product_resource_report \
  --footprint-report build/<preset>/manifests/footprint-report.json \
  --run-manifest build/<preset>/manifests/run-manifest.json \
  --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_small_headless.yaml \
  --format json
```

Use `--format markdown` for a readable report. Optional
`--low-ram-headroom-bytes`, `--low-flash-headroom-bytes`, and
`--low-boot-headroom-bytes` values emit warnings only; no warning budget is
assumed. Missing capacity and runtime-allocation evidence remains unknown.

The manual **Product footprint regression report** workflow is an opt-in
`workflow_dispatch` job. It accepts a baseline revision, candidate revision,
one supported target, optional explicit growth/headroom thresholds, and an
optional existing QEMU smoke run. It uploads the JSON/Markdown report and logs;
it does not run on `pull_request` and does not add mandatory PR build cost.

## Comprehensive Verification & Test Suite

Run these 4 verification steps to ensure environment readiness, headless targets, layer contracts, and host unit tests all pass:

### 1) Environment Doctor Check
Probes compilers, emulators, Python modules, RV32 firmware and all five cross-compile targets, and exits non-zero if any probe fails. To install what is missing, run `tools/environment/setup.sh` (Linux, WSL2, macOS) or `.\tools\environment\setup.ps1` (Windows). Details: [ENV_PREP.md](docs/dev/build/ENV_PREP.md).

```powershell
# Windows PowerShell
.\nirmaan.ps1 doctor

# Linux / WSL / macOS
./nirmaan doctor
```

### 2) Verify All Headless Targets (Full Matrix)
Smoke-test all 5 core architecture targets:

```powershell
# One-shot runner for all 5 architecture targets (Headless Smoke)
python tools/run_qemu_matrix.py --headless --smoke --all-arch

# Or test individually with Nirmaan:
.\nirmaan.ps1 test desktop-x86_64
.\nirmaan.ps1 test desktop-arm64
.\nirmaan.ps1 test desktop-riscv64
.\nirmaan.ps1 test controller-arm32
.\nirmaan.ps1 build --target-yaml delivery/targets/qemu/riscv32_mmu_lite_headless.yaml --smoke
```

### 3) Layer Boundaries, Architecture & ABI Contract Checks
Validates structural integrity, HAL isolation, ownership, CMake dependencies, profile consistency, and syscall ABI consistency:

```bash
# Architectural layer boundary check
python tools/lint/check_layer_references.py

# CMake dependency direction check
python tools/lint/check_cmake_dependencies.py

# HAL dependency isolation
python tools/lint/check_hal_dependency_direction.py

# Placement and VM authority rules
python tools/lint/check_placement.py
python tools/lint/check_vm_authority.py

# Architecture leakage and scheduler ownership checks
python tools/lint/check_arch_leakage.py
python tools/lint/check_scheduler_ownership.py

# Documentation profile consistency check
python tools/check_profiles.py

# Runtime implementation maturity profile gate
python tools/check_implementation_maturity.py --profile RELEASE

# Syscall ABI contract reproducibility check
python tools/abi/syscall_abi.py --check
```

#### Updating & Regenerating Contracts & Baselines
When intentional contract changes or ABI migrations occur:

```bash
# Regenerate build-tree syscall dispatch tables and numbers
python tools/abi/syscall_abi.py --generate

# Update the syscall ABI compatibility lock & hashes
python tools/abi/syscall_abi.py --update-lock

# Update layer reference tech-debt baseline
python tools/lint/check_layer_references.py --write-baseline tools/lint/baselines/layer_references.allowlist

# Audit strict layer/dependency compliance without baselines
python tools/lint/check_layer_references.py --no-baseline
python tools/lint/check_cmake_dependencies.py --no-baseline
```

### 4) Host Unit Tests
Configures and runs unit test suites on Linux or WSL2. They need POSIX threads and
an ELF toolchain, so on native Windows the configure step stops with a message, and
`verify.py --host-tests` reports BLOCKED. On a Windows machine, run them from a
checkout inside the WSL2 filesystem:

```bash
# Configure host tests preset
cmake --preset host-test

# Build host tests
cmake --build --preset host-test

# Run host tests
ctest --preset host-test --output-on-failure

# Or run via automated agent verifier:
python3 tools/agents/verify.py --host-tests
```

### 5) Multi-Architecture GUI & Device Profile Smoke Gates
Verify specialized device profiles (mobile, automotive ECU, drone/robotics RTOS) and GUI display tiers:

```bash
# 1. Multi-Architecture GUI Smoke Matrix (Desktop & Mobile)
python tools/agents/verify.py --gui-smoke

# 2. Automotive ECU Profile Smoke (ARM64 Headless)
python tools/agents/verify.py --profile-smoke automotive

# 3. Mobile Device Profile Smoke (ARM64 & RV64 Headless + Touch GUI)
python tools/agents/verify.py --profile-smoke mobile

# 4. Drone / Robotics / RTOS Profile Smoke (ARM32 MPU & RV32 PMP)
python tools/agents/verify.py --profile-smoke drone
python tools/agents/verify.py --profile-smoke rtos

# 5. Full Qualification Gate (Linters, ABI, Headless Matrix, GUI Smoke)
python tools/agents/verify.py --all
```

### 6) 32-Bit Embedded Board Support & Renode Simulation Gate
Bharat-OS includes a unified embedded board support framework (`platform/boards/`) with memory manifests, templated linker script generation, compile-time stack overflow assertions, and automated link-time MMIO collision detection:

```powershell
# 1. Qualify all embedded board memory manifests (add --elf to check a linked image too)
.\nirmaan.ps1 verify --all-boards
# Or using the direct tool:
python tools/board/validate.py --all

# 2. Qualify a specific board (e.g., STM32F407 Discovery Cortex-M4 or HiFive1 Rev B RV32)
python tools/board/validate.py --board stm32f407_discovery
python tools/board/validate.py --board hifive1_rev_b

# 3. Run embedded board unit & integration tests
.\nirmaan.ps1 test board
# Or with pytest:
pytest quality/tests/board/

# 4. Build embedded target with static runtime for Renode simulation
.\nirmaan.ps1 build stm32f4-renode
# Or using explicit target YAML:
python tools/build.py build --target-yaml delivery/targets/renode/stm32f4_discovery.yaml

# 5. Generate board-aware linker script from template
python tools/board/linker_generator.py --board stm32f407_discovery
```

---

## Nirmaan command cookbook

### Daily commands

```powershell
# Windows PowerShell
.\nirmaan.ps1 build --target-yaml delivery/targets/qemu/x86_64_desktop_headless.yaml --smoke
.\nirmaan.ps1 build --target-yaml delivery/targets/qemu/x86_64_desktop_gui.yaml
.\nirmaan.ps1 build --target-yaml delivery/targets/qemu/arm64_desktop_headless.yaml --smoke
.\nirmaan.ps1 build --target-yaml delivery/targets/qemu/arm64_desktop_gui.yaml
.\nirmaan.ps1 build --target-yaml delivery/targets/qemu/riscv64_desktop_headless.yaml --smoke
.\nirmaan.ps1 run --target-yaml delivery/targets/qemu/riscv64_desktop_gui.yaml --interactive
.\nirmaan.ps1 build --target-yaml delivery/targets/qemu/arm32_mmu_lite_headless.yaml --smoke
.\nirmaan.ps1 build --target-yaml delivery/targets/qemu/riscv32_mmu_lite_headless.yaml --smoke
# 32-Bit Microcontroller & Renode Simulation Targets
.\nirmaan.ps1 build stm32f4-renode
.\nirmaan.ps1 verify --all-boards
.\nirmaan.ps1 test board
# MPU-Only Headless (RTOS Profile)
.\nirmaan.ps1 build --target-yaml delivery/targets/qemu/arm32_rtos_mpu_headless.yaml --smoke
.\nirmaan.ps1 build --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_headless.yaml --smoke
# 64-bit MMU-Lite RTOS Headless
.\nirmaan.ps1 build --target-yaml delivery/targets/qemu/arm64_rtos_mmu_lite_headless.yaml --smoke
.\nirmaan.ps1 build --target-yaml delivery/targets/qemu/riscv64_rtos_mmu_lite_headless.yaml --smoke
.\nirmaan.ps1 build --target-yaml delivery/targets/qemu/x86_64_rtos_mmu_lite_headless.yaml --smoke
```

### One-shot run commands

```bash
# Linux/macOS/WSL
./nirmaan run --target-yaml delivery/targets/qemu/x86_64_desktop_headless.yaml --smoke
./nirmaan run --target-yaml delivery/targets/qemu/arm64_desktop_headless.yaml --smoke
```

> [!NOTE] The `nirmaan` CLI mirrors the functionality of the legacy `build` wrappers; it forwards to `tools/build.py` internally.

The `build` command also accepts `--interactive --gui` to build and launch an interactive GUI target.

### HMEM development and benchmark targets

These narrow targets demonstrate bootstrap or benchmark mechanisms, not a complete userspace or hardware accelerator path.

```bash
./nirmaan build --target-yaml delivery/targets/qemu/x86_64_hmem_demo.yaml --smoke
./nirmaan build --target-yaml delivery/targets/qemu/arm64_hmem_demo.yaml --smoke
python3 tools/bench/run_hmem_bench.py --help
```

The dedicated HMEM benchmark targets cover x86_64, ARM64 and RISC-V 64. Inspect the benchmark runner options and report actual execution, checksums and operation counts. Do not interpret a successful bootstrap as a real GPU/NPU job, HBM allocation or IOMMU isolation test. See the [HMEM contract](docs/architecture/compute/BHCF-001-heterogeneous-memory.md) and [production roadmap](docs/roadmap/HMEM-PRODUCTION-ROADMAP.md).

## 1) Legacy tool entrypoints and command model

Bharat-OS provides two user-facing wrappers:

- `./build.sh` (Linux/macOS/WSL)
- `.\build.ps1` (Windows PowerShell)

Both wrappers forward directly to `tools/build.py`. The Python CLI is authoritative and supports these subcommands:

- `configure`
- `build`
- `package`
- `run`
- `flash`
- `debug`
- `all`

Each subcommand requires exactly one target selector:

- `--target <name>` (legacy targets from `build_config.json`)
- `--target-yaml <path>` (explicit target YAML; preferred under `delivery/targets/`)

Examples:

```powershell
# Windows PowerShell
.\tools\build.ps1 build --target x86_64_desktop_headless
.\tools\build.ps1 all --target x86_64_desktop_headless
.\tools\build.ps1 run --target-yaml delivery/targets/qemu/x86_64_desktop_headless.yaml
```

```bash
# Linux/macOS/WSL
./tools/build.sh build --target x86_64_desktop_headless
./tools/build.sh all --target x86_64_desktop_headless
./tools/build.sh run --target-yaml delivery/targets/qemu/x86_64_desktop_headless.yaml
```

> Legacy positional syntax still works (for example `.\build.ps1 x86_64_desktop_headless --run`), but it is compatibility-only and emits a warning. Prefer explicit subcommands.

### Transitional path compatibility (active migration behavior)

- Preferred target YAML location: `delivery/targets/qemu/*.yaml`
- Preferred target matrix location: `delivery/targets/target_matrix.json`
- Legacy paths under `tools/targets/qemu` and `targets/` are still accepted through alias translation during migration phases and emit migration warnings where applicable.

---

## 2) Host prerequisites by platform

### Toolchain Requirements

`tools/environment/toolchains.yaml` is authoritative for tools, versions and package names; the lists below are a summary.

- **CMake**: 3.20 or newer is required to support the modern preset architecture.
- **Compiler**: LLVM/Clang + LLD is required. Minimum supported version is 14.
- **QEMU**: Version 7.0 or newer is required to ensure consistent emulator behavior.


### Windows host (PowerShell)

Install:

- Python 3
- CMake (3.20+)
- Ninja
- LLVM/Clang + LLD (and `llvm-objcopy`)
- QEMU
- (optional for board flashing) OpenOCD
- (optional for debug) GDB (`gdb` or `gdb-multiarch`)

Typical installs (examples):

```powershell
# Winget examples
winget install Python.Python.3
winget install Kitware.CMake
winget install Ninja-build.Ninja
winget install LLVM.LLVM
winget install SoftwareFreedomConservancy.QEMU
```

Ensure these commands are in `PATH`: `python`, `cmake`, `ninja`, `clang`, `ld.lld`, and the needed `qemu-system-*` binary.

### WSL / Linux host

Install:

- `python3`
- `cmake`
- `ninja-build`
- `clang`, `lld`, `llvm` (for `llvm-objcopy`)
- `qemu-system-x86`, `qemu-system-arm`, and for RISC-V `qemu-system-riscv` (Ubuntu 26.04) or `qemu-system-misc` (Ubuntu 24.04)
- OpenSBI firmware for the RISC-V QEMU runners
- (optional) `openocd` for board flashing
- (optional) `gdb-multiarch`

The RV32 runner expects QEMU's standard
`opensbi-riscv32-generic-fw_dynamic.bin` firmware. Debian and Ubuntu package
only the RV64 image with QEMU; their `opensbi` package supplies the RV32 one, and
the runner uses it. Elsewhere, install the upstream OpenSBI ILP32 generic
firmware into QEMU's firmware search directory.

```bash
tools/environment/setup.sh    # installs the names that this release uses
sudo apt install -y openocd gdb-multiarch
```

### macOS host

Install with Homebrew:

- `python`
- `cmake`
- `ninja`
- `llvm`
- `qemu`
- (optional) `openocd`
- (optional) `gdb`

```bash
brew install python cmake ninja llvm qemu openocd gdb
```

If Homebrew LLVM is not default, export PATH:

```bash
export PATH="$(brew --prefix llvm)/bin:$PATH"
```

---

## 3) Build pipeline stages (what each command does)

### `configure`

Runs CMake configure preset and writes build manifest metadata.

### `build`

Runs configure + compile for the selected preset.

### `package`

Generates packaging artifacts/manifests (run/flash/debug manifests + footprint report).

### `run`

Packages (if needed) and launches QEMU for the target.

### `all`

Build + package + run in one command.

### `flash`

Packages and runs flashing backend (currently OpenOCD backend path).

### `debug`

Generates/validates debug path, but current workflow reports that full debug automation is not yet implemented.

Output layout uses CMake preset name:

- `build/<preset>/...`
- `build/<preset>/manifests/run-manifest.json`
- `build/<preset>/manifests/flash-manifest.json`
- `build/<preset>/manifests/debug-manifest.json`

The build pipeline clears `CMakeCache.txt` before configuring a target. Targets
that share a preset therefore use the selected preset, target definitions and
project defaults, without inheriting options from the previous target. Compiled
outputs are retained and rebuilt when their inputs or compile options change.
Use `all` when compilation is required; `run` packages existing build outputs
and launches QEMU without compiling them.

Every QEMU run rejects `BOOT_FAIL:` output, including targets without a named
boot contract and output received while stopping the emulator. A kernel-entry
marker alone does not override a reported userspace bootstrap failure.
The desktop GUI smoke targets use the same userspace readiness requirements as
their headless counterparts; framebuffer rendering alone does not qualify boot.
Interactive runs retain a healthy emulator until it is closed, and stop with a
failure status when a forbidden marker appears.

The framebuffer boot dashboard uses integer percentages for progress bars.
It can render before a thread owns floating-point state, including on RISC-V
with the supervisor FS field disabled. The existing floating-point widget API
remains available to userspace callers.

### Build instrumentation versus product configuration

`CMAKE_BUILD_TYPE` selects one of three instrumentation values and does not
select an OS target or profile:

| CMake build type | Instrumentation value | Symbols | Optimization | Assertions/invariant checks |
| ---------------- | --------------------- | ------- | ------------ | --------------------------- |
| `Debug`          | `DEBUG`               | on      | unoptimized  | on                          |
| `RelWithDebInfo` | `RELWITHDEBINFO`      | on      | optimized    | off                         |
| `Release`        | `RELEASE`             | off     | optimized    | off                         |

The canonical x86_64 QEMU desktop target is factored through the hidden
`x86_64-qemu-desktop-base` preset. Its Debug, RelWithDebInfo, and Release
presets inherit exactly the same x86_64 / QEMU / DESKTOP / MMU_FULL / GP /
NATIVE product selection. Each configure writes
`build/<preset>/generated/build-configuration.json`; CI compares variants with:

```bash
python3 tools/check_build_variant_equivalence.py \
  build/x86_64-qemu-desktop-debug/generated/build-configuration.json \
  build/x86_64-qemu-desktop-release/generated/build-configuration.json
```

The checker fails on any functional difference. Differences are permitted only
inside the explicit instrumentation object (`variant`, assertions, symbols,
optimization, tracing, test hooks, poisoning, and invariant checking).

Audit findings retained outside this P0 canonical-target change:

- The older `x86_64-debug` preset selects board `host` and host tests while
  `x86_64-dev` selects QEMU; they are distinct products and must not be treated
  as a Debug/Release pair.
- `tiny-mpu-debug` enables allocation classes while `tiny-mpu-release` disables
  them. A follow-up must factor that target through a shared product preset.
- No build-type condition in target YAML resolution changes architecture,
  memory model, scheduler profile, personality, runtime model, or services.
  YAML supplies a preset plus explicit CMake definitions independent of build
  type.
- `HARDENED_RELEASE` is not defined: hardening flags and their supported
  toolchain/backend matrix need a separate contract rather than scope expansion
  in this task.

---

## 4) QEMU usage (desktop/headless/emulator targets)

### Recommended quick workflow

```powershell
.\build.ps1 all --target x86_64_desktop_headless
```

```bash
./build.sh all --target x86_64_desktop_headless
```

### Supported QEMU runners by architecture

- `x86_64` -> `qemu-system-x86_64`
- `arm64` -> `qemu-system-aarch64`
- `riscv64` -> `qemu-system-riscv64`
- `arm32` -> `qemu-system-arm`
- `riscv32` -> `qemu-system-riscv32`

Runtime command includes serial-first bring-up (`-nographic -monitor none -serial stdio`) so headless logs stream to your terminal.

### Run Modes (Smoke vs Interactive)

- **Smoke mode (`--smoke`):** QEMU exits automatically once the boot success marker is detected or a timeout is reached. Useful for CI.
- **Interactive mode (`--interactive`):** QEMU stays open until manually closed. Default for GUI targets.

### Display Overrides

- **`--gui`:** Force graphical display enabled.
- **`--headless`:** Force graphical display disabled (`-nographic`).

---

## 5) Preset command cookbook

### Daily commands

```powershell
# PowerShell
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/x86_64_desktop_headless.yaml --smoke
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/x86_64_desktop_gui.yaml --interactive
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/x86_64_showcase_gui.yaml --interactive
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/arm64_desktop_headless.yaml --smoke
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/arm64_desktop_gui.yaml --interactive
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/riscv64_desktop_headless.yaml --smoke
.\tools\build.ps1 run --target-yaml delivery/targets/qemu/riscv64_desktop_gui.yaml --interactive
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/arm32_mmu_lite_headless.yaml --smoke
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/riscv32_mmu_lite_headless.yaml --smoke
# MPU-Only Headless (RTOS Profile)
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/arm32_rtos_mpu_headless.yaml --smoke
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_headless.yaml --smoke
# 64-bit MMU-Lite RTOS Headless
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/arm64_rtos_mmu_lite_headless.yaml --smoke
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/riscv64_rtos_mmu_lite_headless.yaml --smoke
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/x86_64_rtos_mmu_lite_headless.yaml --smoke
```

```bash
# WSL/Linux/macOS
./tools/build.sh all --target-yaml delivery/targets/qemu/x86_64_desktop_headless.yaml --smoke
./tools/build.sh all --target-yaml delivery/targets/qemu/x86_64_desktop_gui.yaml --interactive
./tools/build.sh run --target-yaml delivery/targets/qemu/x86_64_showcase_gui.yaml --interactive
./tools/build.sh all --target-yaml delivery/targets/qemu/arm64_desktop_headless.yaml --smoke
./tools/build.sh all --target-yaml delivery/targets/qemu/arm64_desktop_gui.yaml --interactive
./tools/build.sh all --target-yaml delivery/targets/qemu/riscv64_desktop_headless.yaml --smoke
./tools/build.sh run --target-yaml delivery/targets/qemu/riscv64_desktop_gui.yaml --interactive
./tools/build.sh all --target-yaml delivery/targets/qemu/arm32_mmu_lite_headless.yaml --smoke
./tools/build.sh all --target-yaml delivery/targets/qemu/riscv32_mmu_lite_headless.yaml --smoke
# MPU-Only Headless (RTOS Profile)
./tools/build.sh all --target-yaml delivery/targets/qemu/arm32_rtos_mpu_headless.yaml --smoke
./tools/build.sh all --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_headless.yaml --smoke
# 64-bit MMU-Lite RTOS Headless
./tools/build.sh all --target-yaml delivery/targets/qemu/arm64_rtos_mmu_lite_headless.yaml --smoke
./tools/build.sh all --target-yaml delivery/targets/qemu/riscv64_rtos_mmu_lite_headless.yaml --smoke
./tools/build.sh all --target-yaml delivery/targets/qemu/x86_64_rtos_mmu_lite_headless.yaml --smoke
```

The showcase target also supports a CI-friendly end-to-end check without a
window server. It still creates the emulated display, and requires the messages
that the shell writes after its first picture and after Home, and stable
userspace boot markers before passing:

```bash
./tools/build.sh all --target-yaml delivery/targets/qemu/x86_64_showcase_gui.yaml --headless --smoke
```

For pixel-level evidence, use the GUI visual smoke harness. Unlike the serial
smoke command, this command builds and packages from the target YAML, starts a
windowless QEMU display with private serial and QMP channels, waits for the
display and first-present markers, validates a QMP `screendump` against the mode
reported by the guest, and requires that the splash screen and Home differ.
`--input` also presses Tab and clicks a tile, and requires a visible answer to both. On the desktop
targets it first uses the three windows with the mouse, the keyboard and, where the target has
`virtio-multitouch-pci`, with fingers:

```bash
python3 tools/test/qemu_gui_smoke.py \
  --target delivery/targets/qemu/x86_64_showcase_gui.yaml --input
```

The test rejects malformed captures, dimension mismatches, fewer than eight
distinct RGB colors, or a frame where less than one percent of pixels differ
from the dominant color. These thresholds may be made stricter with
`--minimum-colors` and `--minimum-non-dominant-ratio`; lowering them is intended
only for focused diagnosis, not for CI. The default evidence directory is
`build/<preset>/artifacts/gui-smoke/` and contains `splash.ppm`,
`home.ppm`, with `--input` also `after-key.ppm`, `after-click.ppm` and `windows-*.ppm`, `serial.log`, and `qemu.log`. These are generated evidence and must not be
committed.

## 5.1 Canonical headless smoke-test commands (all 5 architectures)

All commands verified with `[Run] PASS` on QEMU. Build + package + run in one shot.

| Architecture | Profile       | Memory Model | Target YAML                           |
| ------------ | ------------- | ------------ | ------------------------------------- |
| x86_64       | Desktop GP    | MMU-Full     | `x86_64_desktop_headless.yaml`        |
| arm64        | Desktop GP    | MMU-Full     | `arm64_desktop_headless.yaml`         |
| riscv64      | Desktop GP    | MMU-Full     | `riscv64_desktop_headless.yaml`       |
| arm32        | Edge MMU-Lite | MMU-Lite     | `arm32_mmu_lite_headless.yaml`        |
| riscv32      | Edge MMU-Lite | MMU-Lite     | `riscv32_mmu_lite_headless.yaml`      |
| arm32        | RTOS MPU      | MPU-Only     | `arm32_rtos_mpu_headless.yaml`        |
| riscv32      | RTOS MPU      | MPU-Only     | `riscv32_rtos_mpu_headless.yaml`      |
| riscv32      | RTOS MPU, one CPU, 3.75 MiB of RAM | MPU-Only | `riscv32_rtos_mpu_small_headless.yaml` |
| arm64        | RTOS MMU-Lite | MMU-Lite     | `arm64_rtos_mmu_lite_headless.yaml`   |
| riscv64      | RTOS MMU-Lite | MMU-Lite     | `riscv64_rtos_mmu_lite_headless.yaml` |
| x86_64       | RTOS MMU-Lite | MMU-Lite     | `x86_64_rtos_mmu_lite_headless.yaml`  |

The ARM32 MPU targets (`arm32_rtos_mpu_headless` and `arm32_rtos_mpu_smp_headless`) emulate a Cortex-R52 on the Arm MPS3 board with the AN536 image, which needs QEMU 9.0 or later; on Ubuntu 24.04 and Debian 12 `tools/environment/setup.sh` builds one for them. On the real board only the one-core build can work: that board has no exclusive access (LDREX/STREX) to memory that both cores share, and every lock in the kernel needs it. Neither build has run on real hardware yet.

```powershell
# PowerShell (Windows)

# 64-bit desktop-class targets (MMU-Full)
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/x86_64_desktop_headless.yaml --smoke
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/arm64_desktop_headless.yaml --smoke
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/riscv64_desktop_headless.yaml --smoke

# 32-bit edge/embedded targets (MMU-Lite)
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/arm32_mmu_lite_headless.yaml --smoke
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/riscv32_mmu_lite_headless.yaml --smoke

# MPU-Only targets
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/arm32_rtos_mpu_headless.yaml --smoke
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_headless.yaml --smoke

# 64-bit MMU-Lite targets
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/arm64_rtos_mmu_lite_headless.yaml --smoke
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/riscv64_rtos_mmu_lite_headless.yaml --smoke
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/x86_64_rtos_mmu_lite_headless.yaml --smoke
```

### Kernel size

Most of the RAM that a kernel needs is for tables with one entry per CPU. Three build
values in `cmake_defs` of a target decide it:

| Value | Meaning | Default |
|---|---|---|
| `BHARAT_MAX_CORES` | CPUs that the kernel can run, 1 to 8. More CPUs on the board stay unused. | 8 |
| `BHARAT_USER_IMAGE_BASE` | RISC-V 32 with MPU only: where the RAM for programs starts. | `0x84000000` |
| `BHARAT_MPU_USER_SIZE` | RISC-V 32 with MPU only: how much RAM programs get. No program can be larger than the alignment of the start. | `0x100000` |

A target that is built from a pack gets `BHARAT_MAX_CORES` from `target.cpus` of the pack.

## 5.2 Canonical headless run commands (WSL/Linux/macOS)

### Personality Targets (Linux & Android)

You can explicitly build the desktop GP profile with a specific personality:

```bash
./tools/build.sh all --target x86_64_desktop_headless_linux
./tools/build.sh all --target x86_64_desktop_headless_android
```

These test targets assert that the ABI boundaries and dispatch tables do not cause build breakage or kernel panics during early boot.

```bash
./tools/build.sh all --target-yaml delivery/targets/qemu/x86_64_desktop_headless.yaml --smoke
./tools/build.sh all --target-yaml delivery/targets/qemu/arm64_desktop_headless.yaml --smoke
./tools/build.sh all --target-yaml delivery/targets/qemu/arm32_mmu_lite_headless.yaml --smoke
./tools/build.sh all --target-yaml delivery/targets/qemu/riscv64_desktop_headless.yaml --smoke
./tools/build.sh all --target-yaml delivery/targets/qemu/riscv32_mmu_lite_headless.yaml --smoke
```

## 5.3 GUI presets (examples)

```powershell
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/x86_64_desktop_gui.yaml --interactive
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/arm64_desktop_gui.yaml --interactive
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/arm32_edge_gui.yaml --interactive
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/riscv64_desktop_gui.yaml --interactive
.\tools\build.ps1 all --target-yaml delivery/targets/qemu/riscv32_edge_gui.yaml --interactive
```

```bash
./tools/build.sh all --target-yaml delivery/targets/qemu/x86_64_desktop_gui.yaml --interactive
./tools/build.sh all --target-yaml delivery/targets/qemu/arm64_desktop_gui.yaml --interactive
./tools/build.sh all --target-yaml delivery/targets/qemu/arm32_edge_gui.yaml --interactive
./tools/build.sh all --target-yaml delivery/targets/qemu/riscv64_desktop_gui.yaml --interactive
./tools/build.sh all --target-yaml delivery/targets/qemu/riscv32_edge_gui.yaml --interactive
```

## 5.4 Legacy positional example requested by users

```powershell
.\build.ps1 x86_64_desktop_headless --run
```

Equivalent modern command:

```powershell
.\build.ps1 all --target x86_64_desktop_headless
```

---

## 6) Package-only and run-only workflows

```powershell
.\build.ps1 build --target x86_64_desktop_headless
.\build.ps1 package --target x86_64_desktop_headless
.\build.ps1 run --target x86_64_desktop_headless
```

```bash
./tools/build.sh build --target x86_64_desktop_headless
./tools/build.sh package --target x86_64_desktop_headless
./tools/build.sh run --target x86_64_desktop_headless
```

YAML target path equivalent:

```bash
./build.sh all --target-yaml delivery/targets/qemu/x86_64_desktop_headless.yaml
```

---

## 7) Debug workflow

---

## 8) Board and hardware flashing workflow

---

## 9) Discovering available presets and targets

---

## 10) Matrix commands

You can build and test all QEMU targets at once:

```bash
# Build and smoke-test all headless targets
python3 tools/run_qemu_matrix.py --headless --smoke

# Build all GUI targets without launching
python3 tools/run_qemu_matrix.py --gui --build-only
```

### Documentation and Profile Consistency

To ensure that all build profiles are properly documented in the README and architecture docs:

```bash
python3 tools/check_profiles.py
```

---

## 11) Wrapper script summary (`build.ps1` and `build.sh`)

- Root wrappers (`/build.sh`, `/build.ps1`) are the stable commands users should run.
- `tools/build.sh` and `tools/build.ps1` are compatibility shims.
- New build/run feature behavior must be implemented in `tools/build.py`.

# Userspace runtime model

YAML targets may select an independent root userspace policy with
`userspace.runtime_model`: `direct`, `static`, `light`, or `full`. The target
resolver defaults omitted values to `full` during migration. It passes the
resolved `BHARAT_USERSPACE_RUNTIME_MODEL` to CMake and packages exactly one root:
`user_smoke`, `rt-supervisor`, `init-lite`, or `init`, respectively. Unknown
values and the unsupported top-level `runtime_model` spelling fail validation.

# Industry packs

A pack (`delivery/packs/<industry>/<name>.yaml`) says what one product is made of.
The resolver checks it and builds nothing:

```bash
./nirmaan board list                                                          # unified board catalogue
./nirmaan board list --arch arm64 --format json                               # machine-readable board inventory
./nirmaan board info qemu-virt-arm64                                          # board capabilities & qualification
./nirmaan board validate stm32f407_discovery                                  # validate board manifest/catalogue entry
./nirmaan pack list                                                           # list all product packs & status
./nirmaan pack info industrial/monitor                                        # inspect pack components & profiles
./nirmaan pack validate industrial/monitor --board qemu-virt-arm64            # board-pack compatibility check
./nirmaan product plan --pack industrial/monitor --board qemu-virt-arm64       # deterministic product build plan
./nirmaan product build --pack industrial/monitor --board qemu-virt-arm64 --mode release --smoke
./nirmaan product verify --manifest build/arm64-edge/manifests/product-manifest.json
./nirmaan resolve --pack delivery/packs/industrial/monitor.yaml --output build/monitor.json
./nirmaan resolve --target delivery/targets/qemu/arm64_rtos_mmu_lite_headless.yaml  # services of a target
python3 -m tools.pack_resolver check   # all packs and the list of parts, as in CI
python3 -m tools.pack_resolver report build/arm64-edge/manifests/pack-report.json   # what a built image has
```

```powershell
# Windows PowerShell product workflow
.\nirmaan.ps1 product plan --pack industrial/monitor --board qemu-virt-arm64
.\nirmaan.ps1 product build --pack industrial/monitor --board qemu-virt-arm64 --mode release --smoke
.\nirmaan.ps1 product verify --manifest build/arm64-edge/manifests/product-manifest.json --require-emulator
```

A target can name a pack (`pack: industrial/monitor`). Its build then takes the switches
and programs from the pack, compares the finished image with it and writes
`build/<preset>/manifests/pack-report.json`. A smoke run adds what it saw:

```bash
./nirmaan run --target-yaml delivery/targets/qemu/arm64_industrial_monitor_headless.yaml --smoke
```

Every kernel build writes `kernel/kernel.map`, the list of the object files in the kernel.

Exit codes for a pack: 0 resolved, 1 refused (the pack is wrong), 2 the tool cannot run or
the list of parts is wrong, 3 blocked (something that the pack needs is unfinished). The
rules are in `docs/architecture/hardware-capability-packs.md`.

Tests of the build and check tools:

```bash
python3 -m pytest -q quality/tests/pack_resolver quality/tests/tools tools/build/tests
```

# Native syscall ABI reproducibility

Verify the Native manifest, compatibility lock, and deterministic generated
numbers/table artifacts without writing into the source tree:

```bash
python3 tools/abi/syscall_abi.py --check
python3 -m unittest tools.abi.test_syscall_abi
```

Intentional, reviewed Native syscall additions require an explicit
`python3 tools/abi/syscall_abi.py --update-lock`; see
`docs/dev/native-syscall-abi-change.md` for the full procedure.

# Runtime implementation maturity gate

The five canonical headless smoke contracts require real bootstrap service
evidence (`NAMESVC_USER_ENTRY`, `NAMESVC_MAIN_ENTER`, `NAMESVC_READY`,
`PROCESS_MANAGER_LAUNCH`, `PROCESS_MANAGER_READY`, `BOOT_CLASS_CORE_READY`).
Init entry, packaging, and `SERVICE_GRAPH_COMPLETE` alone cannot qualify boot.
Validate the parser with `bash tools/testing/test_check_boot_log.sh`.

These development targets select `BHARAT_INIT_CORE_BOOTSTRAP_ONLY`, packaging
the real init/namesvc/process_manager ELFs and resolving that explicit P0 graph.
It does not qualify the full production graph, service RPC, or graphical boot.
Headless EDGE and DESKTOP profiles select no graphical boot daemon when
`BHARAT_BOOT_GUI=OFF`.

```bash
./tools/build.sh all --target-yaml delivery/targets/qemu/x86_64_desktop_headless.yaml --smoke
./tools/build.sh all --target-yaml delivery/targets/qemu/arm64_desktop_headless.yaml --smoke
./tools/build.sh all --target-yaml delivery/targets/qemu/riscv64_desktop_headless.yaml --smoke
./tools/build.sh all --target-yaml delivery/targets/qemu/arm32_mmu_lite_headless.yaml --smoke
./tools/build.sh all --target-yaml delivery/targets/qemu/riscv32_mmu_lite_headless.yaml --smoke
python3 tools/run_qemu_matrix.py --headless --smoke --all-arch
CC=clang bash tools/testing/test_bootstrap_recovery.sh
```

The focused runner uses the x86_64 generated configuration and compiles nine
host test executables plus component-policy and boot-log checks. It is separate
from the broad `host-test` preset, which currently has unrelated stale source
paths. See `docs/reviews/boot-flow-p0-001-recovery.md` for recorded results and
`docs/adr/ADR-036-bootstrap-service-readiness.md` for ownership/lifecycle limits.

Every configure/build action checks `interface/contracts/implementation_maturity.json` before the
linker runs. Targets declare `implementation_maturity.profile`; release and hardened profiles reject
`STUB` and `TEST_ONLY` implementations. A development
target may explicitly opt in with `implementation_maturity.allow: [STUB]` (and/or `TEST_ONLY`) in its
target YAML. The focused standalone check is:

```bash
python3 tools/check_implementation_maturity.py --profile RELEASE
```

## Architecture dependency linting

The layer-reference and CMake target-dependency gates apply the repository's
checked-in technical-debt baselines by default. The CMake verifier reads the
latest File API reply index and analyzes every codemodel configuration; a
missing or inconsistent graph fails regardless of `--strict`. With `--strict`,
unbaselined architecture violations also return non-zero:

```bash
python3 tools/lint/check_layer_references.py --strict
python3 tools/lint/check_cmake_dependencies.py --strict
```

Use `--no-baseline` for an explicit audit of all known debt. A custom baseline
can still be selected with `--baseline <path>`.

# HMEM/Tensor QEMU benchmarks

The release-style HMEM benchmark profiles enable benchmark telemetry while
keeping it disabled in normal builds. Run one certified 64-bit QEMU target or
the three-target matrix with:

```bash
python3 tools/bench/run_hmem_bench.py --target delivery/targets/qemu/x86_64_hmem_bench_release.yaml
python3 tools/bench/run_hmem_bench.py --matrix
```

Results are written as JSON and CSV below `build/bench-results`. Deterministic
copy/allocation/checksum metrics are validation gates. QEMU elapsed time is only
a software-overhead indicator, not real GPU/NPU/DMA performance evidence. See
`quality/benchmarks/README.md` for the evidence and claim boundary.

The desktop GUI targets select the same explicit CORE bootstrap graph as the
headless desktop targets: real `namesvc` and `process_manager` readiness is
required while the boot dashboard renders. This does not qualify the wider
production service graph. RTOS targets explicitly select the STATIC runtime
(`rt-supervisor`); their contract requires the supervisor to validate its launch
ABI, enter userspace, run several `services/rt_task` programs at once, end one that
leaves its memory, and restart others. The MPU targets retain their protection requirements;
a hardware/backend capability failure is a failed run.

MMU-Lite builds include the real eager address-space and protection-domain
implementation even when `BHARAT_ENABLE_ADVANCED_VM` is disabled. Demand paging,
COW and other optional VM features remain disabled by the RTOS profile. The flat
VMM stub cannot load a protected userspace supervisor. ARM64 Linux boot uses a
raw kernel image (`elf_to_bin` packaging), so QEMU supplies the DTB and initrd;
the kernel ELF remains the debugging artifact.

SMP bootstrap uses the normalized HAL CPU inventory used by scheduler
partitioning. When firmware provides no CPU inventory, only the BSP is confirmed;
bootstrap does not invent APs from the board policy's maximum. A known AP that
fails to come online still causes strict RT boot failure. The current x86 INIT/SIPI path is exercised by the SMP smoke target; physical-board qualification remains separate.

`python3 tools/agents/verify.py --smp-smoke` boots the x86_64, ARM64 and RISC-V 64
`*_desktop_smp_headless` targets with four CPUs. The runner reads `SMP_ONLINE_MASK` from
the guest log and fails the target when the count differs from `required_online_cpus`.
The canonical matrix (`run_qemu_matrix.py`) uses one CPU.

Early metadata allocations preserve the full span of every reserved boot module,
including reservations between the allocation endpoints and those reached after
alignment. Overflow fails the allocation. The STATIC root uses the canonical
userspace ELF layout with its own entry (`NO_CRT0`) and static linking.
