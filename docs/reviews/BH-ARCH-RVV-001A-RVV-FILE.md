# BH-ARCH-RVV-001A — RISC-V Vector Foundation

## Status

This review records the first isolated RVV 1.0 foundation PR. It does not claim complete userspace vector support. Production threads, schedulers, traps, personality signal frames and public ABIs were not changed.

## Part A — RISC-V 64 Linux scalar toolchain

The Ubuntu 24.04 package set provides GCC 13.3.0 and glibc 2.39 cross-development packages:

- `gcc-riscv64-linux-gnu`
- `libc6-dev-riscv64-cross`
- `libc6-riscv64-cross`

The Linux-hello build now uses an explicit RISC-V 64 compiler selection:

- Cache variable: `BHARAT_RISCV64_LINUX_CC`
- Environment override: `BHARAT_RISCV64_LINUX_CC`
- Required compiler target: `riscv64-linux-gnu`
- Required ISA: `-march=rv64gc`
- Required ABI: `-mabi=lp64d`
- Required output: static, no ELF interpreter and no `DT_NEEDED` entries

The existing `__riscv_vector` compile guard remains. The post-build validator additionally checks `Tag_RISCV_arch`, dynamic-link requirements and disassembled instructions. A scalar executable was verified to declare `rv64gc`/LP64D and a vector-enabled executable was verified to declare `_v1p0`, `_zve*` and `_zvl*`.

## Part B — RISC-V architecture audit

### Existing support

- RISC-V 64 and RISC-V 32 have separate CPU-capability registries and HAL exports.
- RV64 has per-CPU feature probing for standard bitmanip compile-time defines and raw RISC-V `V` on the machine/Shakti path.
- RISC-V context switching saves general registers, status and PC in `core/arch/riscv/common/context_switch.S`.
- RISC-V 64 already has FP state (`fsd/fld`, `fcsr`) in `arch_ext_state_t`; the unit is currently eager and without lazy handling.
- RISC-V trap entry/return in `core/arch/riscv/common/trap_entry.S` saves general registers and trap CSRs.
- RISC-V ELF loading validates the expected RV64/RV32 machine.
- Linux signals use architecture-generic personality frame helpers, with RISC-V-specific frame support absent for RVV state.
- RV32 and RV64 hardware discovery currently publish `has_vector=false`, regardless of raw CPU feature discovery.

### Missing for RVV 1.0

1. No safe runtime check of RVV availability before executing `vlenb`.
2. No per-CPU RVV register-length validation or migration policy.
3. No production `vl`, `vtype`, `vstart`, `vcsr`, status-register or register save/restore integration.
4. No lazy or eager allocation policy.
5. No scheduler hook for separate RVV state, and no ownership/lifecycle integration.
6. No Linux vector signal-frame format or `sigreturn` restoration.
7. No ELF `riscv:V`/`Tag_RISCV_arch` userspace feature reporting.
8. No hardware CPU-to-CPU compatible-`vl` migration rule.
9. No kernel leak prevention for vector registers across userspace or personality transitions.
10. No real-hardware qualification; only QEMU or isolated tests may establish support.

## Part C — Isolated primitives

The standalone foundation is in:

- `core/arch/riscv/riscv64/rvv_context.h`
- `core/arch/riscv/riscv64/rvv_context.c`
- `core/arch/riscv/riscv64/rvv_context.S`

It provides overflow/alignment checking, explicit initialization, secure clearing, `vlenb` probing, and all-32-vector-register save/restore with `vl`, `vtype`, `vstart` and `vcsr`. The files are not linked into the kernel and are not attached to thread/process structures.

## Part D — Future configurability

The proposed context is externally sized and never allocated by scalar/thread code. Its storage is calculated from `vlenb`, rounded with overflow checks. Scalar-only builds retain zero persistent per-thread vector overhead because no RVV context is attached.

Future integration must select per-CPU support from the existing CPU-capability and HAL feature registries. It must support 128-bit, 256-bit and other VLENs where VLENB is discovered safely. MMU, MMU-Lite and MPU paths must not share a one-size-fits-all buffer.

## Part E — Integration design

### Allocation and switching

Preferred next step: lazy allocation. The thread object should contain a pointer and generation state only, not a fixed vector buffer. Allocation occurs only after an RVV first-use trap or an explicit personality capability gate.

### Status registers

Integrate `VS` bits in `sstatus`/`SSTATUS` using the existing RISC-V trap/context abstractions. Kernel entry must set vector state off or otherwise prevent kernel use. Scalar entries must not assume `VS=off` after a trap.

### First-use trap

Use an illegal-instruction/first-use trap path only after confirming raw RVV support and a `vlenb`-compatible CPU. Mark state clean, dirty or off explicitly. Reject vector instructions for unsupported processes.

### Migration

Migration requires CPU VLEN and enabled extensions to match the saved context. VLEN incompatibility must migrate/fail rather than silently rescale `vl` or `vtype`.

### Interrupts and exceptions

Save before any handler that might execute vector code. Restore only at the original privilege transition. First-use traps must not corrupt existing user vector state.

### RT scheduling

Lazy state is predictable for scalar tasks and avoids fixed overhead. Eager state is predictably expensive and is unsuitable for compact MPU/RT targets. Document/save costs before enabling RT vector support.

### Fork, exec and exit

Fork copies vector state or marks the child clean; exec clears user vector state; exit clears and frees only the lazy context. Native and Linux personalities must share the same mechanism rather than separate implementations.

### Signals

Future Linux signal frames must preserve vector state separately from FP state, include the Linux RVV context record and restore it through `sigreturn`. Native personality behavior must remain isolated.

### Security

Clear freed and newly allocated registers with the existing context-clear primitive. Prevent stale values across fork, exec, signal return and migration. No vector capability may be exposed until the save/restore path is complete.

## Verification

Synthetic host tests cover scalar/vector ELF rejection, arithmetic overflow/alignment and context layout. Real-RVV register save/restore verification requires a QEMU CPU with `V=1` and a bare or Linux test environment. QEMU 8.2.2 can identify RVV CPU support, but no claim of complete save/restore is made without a live marker.

### Recorded evidence

- RISC-V 64 Linux personality smoke: **PASS**. `USER_INIT: LINUX_PROGRAM_OK` and the headless boot contract passed all 41 required markers.
- Scalar executable: **PASS**. GCC 13.3.0 produced `rv64i2p1_m2p0_a2p1_f2p2_d2p2_c2p0_zicsr2p0_zifencei2p0_zmmul1p0`, with no dynamic section, no linked shared library and no RVV disassembled instructions.
- Vector executable negative test: **PASS** (validator rejection). GCC 13.3.0 produced `v1p0`/`zve*`/`zvl*` ISA attributes and the validator exited `BLOCKED`.
- One-boot RISC-V 64 architecture benchmark: **PASS**. Linux-personality `getpid` median was 4.09 µs, `clock_gettime` 5.24 µs and `yield` 6.25 µs under QEMU TCG. The toolchain report records GCC 13.3.0, `riscv64-linux-gnu`, `rv64gc`, `lp64d` and GNU static libc validation.
- Binary size: RISC-V 64 Linux `linux_hello` was 573,328 bytes and `kernel/kernel.elf` was 685,328 bytes in the verified smoke build.
- Linux benchmark memory: 34,573 KiB was the largest Linux-layer benchmark/copy footprint in the one-boot report.
- Host focused tests: **PASS**, 46 tests.
- Agent static verification: **PASS** for applicable linters.
- SMP smoke: **BLOCKED: timeout** after 10+ minutes of continuous verification with no terminal verdict; no SMP PASS is claimed.
- Mandatory five-target QEMU matrix: **PASS** for x86_64, ARM64, ARM32, RISC-V 64 and RISC-V 32.
- Real bare-RVV register save/restore marker: **BLOCKED** in QEMU 8.2.2 by the bare OpenSBI harness, not by a scalar/RVV test failure. The isolated primitives are not linked into the kernel and no live RVV save/restore PASS is claimed.
- RISC-V 32 MMU-Lite and compact MPU smoke builds: **PASS** in the completed build/run attempts; no scalar behavior was weakened.
