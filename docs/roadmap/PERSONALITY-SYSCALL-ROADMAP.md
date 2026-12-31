---
title: Multi-personality syscall delivery roadmap
status: Proposed
owner: Kernel & Personalities Working Group
last_updated: 2026-12-31
tags:
  - roadmap
  - syscall
  - personalities
---

# Multi-personality syscall delivery roadmap

Use the [support architecture](../architecture/syscall/personality-syscall-support.md) and [current catalogue](../architecture/syscall/personality-syscall-catalogue.md). These proposed work packages elaborate the existing [personality roadmap](../architecture/personalities/roadmap.md); reconcile with open issues/active agents before assignment. They are not completed features, and no GitHub issue number or delivery date is assumed.

![Dependency-oriented compatibility roadmap](../assets/architecture/syscall/personality-delivery-roadmap.svg)

For task-level API and mechanism mappings, use the [syscall family implementation map](../architecture/syscall/syscall-family-implementation-map.md), especially its native ID/operation table and per-family acceptance criteria.

## P0 — establish trustworthy coverage and complete the common foundation

| Work package | Scope and dependencies | Acceptance |
|---|---|---|
| BH-SC-COV-001 | Tooling only: pin Linux UAPI baseline per ISA, extract actual table registrations, native manifest and lock, POSIX subset, Windows local indices; Android joins Linux + device feature list. No kernel changes. | Reproducible JSON + Markdown, unresolved macros/duplicate IDs fail CI; four Linux ABIs, RV32 explicitly unsupported, no false PASS. |
| BH-SC-SEM-002 | Audit registered Linux calls for flags, error paths, target PID, resource limits, usercopy, short writes, socketpair approximation, ioctl commands and known fake-success cases; coordinate with active kernel agent. | Per-option tests against reference Linux; report incomplete cases; fix or fail closed. |
| BH-SC-NATIVE-003 | Audit native manifest/operations, SDK wrappers and capability rights; verify error handling, profile availability, revocation, local versus home CPU path and RT-safe subset. | ABI gate; capability negative tests and cross-core four-CPU stress where applicable, native-only size and latency report. |
| BH-SC-FS-004 | Shared VFS/storage service integration; authenticated handle lifetimes and limits, directory/metadata operations, bounded path resolution, RAMFS first and persistence later. Coordinate with existing FS work. | Native SDK and Linux apps independently create/read/rename/unlink files and cannot escape granted directories; cleanup on process exit; interrupted I/O and power-loss tests appropriate to backend. |
| BH-SC-POSIX-005 | After service contract: BharatLibC stage 2 filesystem APIs and stage 3 threads/TLS/VM synchronization. No new raw POSIX ABI. | Same source builds on host and native guest; native shell reads files, waits, uses pipes on enabled profiles; MPU bounded subset tests, no mandatory fork. |
| BH-SC-LINUX-006 | Finish practical Linux libc process/thread compatibility: robust futex, PI options, clone flags, rseq semantics or correct refusal, resource limits and signal/timeout behavior, time64 variant parity. | Static glibc and musl tests; differential expected errno; signal/exec/migration stress; successful build is not sufficient. |

## P1 — practical application compatibility

| Work package | Scope and dependencies | Acceptance |
|---|---|---|
| BH-SC-LINUX-007 | After VFS and VM: file-backed mmap, immutable executable authority from files, ELF interpreter/PT_INTERP, dynamic libraries, TLS/auxv, relocation in user loader; no ambient executable authority. | Unmodified dynamic hello and selected BusyBox shell workloads on Full MMU; pipes, redirection, wait and permissions. Offer-based exec remains supported. |
| BH-SC-NET-008 | Network service authority adapter with socket lifecycle, Unix socket semantics, TCP/UDP, poll/epoll and bounded buffers; no unrestricted raw networking. | Native and Linux/POSIX client/server programs, loopback plus QEMU NIC where available, descriptor passing and cancellation tests. |
| BH-SC-TERM-009 | TTY/PTY, session/process-group semantics, controlling terminal, termios and console signals. | Interactive shell pipeline and foreground/background jobs; real terminal input test. |
| BH-SC-ANDROID-010 | Pin NDK/API, compile ordinary Bionic NDK program, get linker/TLS/futex/time semantics and minimal device nodes. Depends on Linux core; start audit in parallel. | Unmodified same-ISA Bionic executable in guest on selected Full MMU target; documented syscall trace and failures; no APK claim. |
| BH-SC-BINDER-011 | Design and implement capability-backed Binder bridge with death notification, handle/FD transfer, bounded queues, correct IOCTL and thread behavior; coordinate existing Binder work. | Real client/server transactions and malicious buffer/handle/offset tests in guest, process death cleanup, no authority escalation or cross-core lock bypass. |
| BH-SC-WIN-012 | Audit local NT ABI v1; define pinned runtime target, safe PE32/PE32+ image loader and minimal userspace NT adapter, image policy and imports. | PE guest program starts and exits, malformed image fails, exact ABI proven; no claim of Windows binary compatibility beyond test. |
| BH-SC-WIN-013 | Extend VM/sections, files, multiple object wait, timers, synchronization and NTSTATUS semantic tests on common services. Depends on guest runner and VFS. | Guest PE test for handles/events/mapping/files; post-exit lifetime; handle duplication/revocation cleanup; ordinary native images unaffected. |

## P2 — broader ecosystem, scaling and qualification

| Work package | Scope | Acceptance |
|---|---|---|
| BH-SC-ART-014 | Android service manager, ART, zygote/launch semantics, graphics/audio/input/sensors, package capability policy. | Selected APK runs through actual ART/service stack on Full MMU; permissions and isolation tests. |
| BH-SC-WIN-015 | Compatible user-mode runtime (evaluate open-source runtime integration and license obligations), Win32 console/files/sockets, graphics only after UI service contracts. | Named application workloads and runtime versions, not arbitrary EXE support. |
| BH-SC-ASYNC-016 | Bounded async completion APIs; evaluate io_uring semantic subset, scalable epoll, advanced zero-copy buffers, only with measured need. | Cancellation, queue limits, overload fairness, cross-core cleanup, p95/p99 and instruction counts. |
| BH-SC-ABI-017 | RV32 Linux feasibility and missing architecture-specific ABI, RVV userspace context/signal/migration isolation, additional compat ABIs only if separately approved. | Per-ISA/floating/vector state tests, actual ABI-specific compiler and ELF attribute validation. RVV work is not a benchmark-only toolchain change. |
| BH-SC-QUAL-018 | POSIX feature conformance suite, Linux syscall differential testing, Bionic/NT semantic suites, fuzzing, hardware timing/size measurements. | Published evidence with kernel/runtime/compiler revisions, profile, observed CPUs, supported options, memory overhead and actual hardware results. |

## Parallel work without kernel conflicts

- Begin COV-001 (tooling/report) independently of scheduler/VM work. Independently review Linux/Bionic/NT semantic requirements and tests using current interfaces.
- FS service owner exposes one authority contract; POSIX/Linux/Windows/Android adapters consume it rather than duplicating storage policy.
- Assign one owner to shared kernel primitives, capability operations, architecture entry and extended register state. Avoid simultaneous incompatible ABI or scheduler changes.
- Binder protocol, native libc, Windows loader and network adapter can be separate branches after their dependencies are agreed. Do not pre-allocate permanent native syscall IDs.

## Machine-readable evidence design (planned)

A future generator should emit an entry per interface, ABI, visible number or symbol, architecture, protection model, execution profile and option group. Fields: upstream revision, identifier, registration, handler, build feature, semantic status, supported/unsupported flags, resource authority, expected error, tests, observed runtime markers, commit, required/observed CPUs and evidence link. Native operation inventory separately keyed by invoke operation ID; POSIX keyed by function and backend; Android additional protocol keyed by device/command/API level; Windows keyed by local index/symbol and runtime version.

| Status | Meaning |
|---|---|
| Unregistered | No entry in the active build |
| Registered | Source entry exists; no implied working semantics |
| Partial | Some options work; missing semantics recorded |
| Host-tested | Named host tests passed; mocks identified |
| Guest-tested | Named unmodified/target-native program exercised option in guest |
| Hardware-tested | Named physical board and measured result |
| Unsupported / excluded | Explicit error or documented scope exclusion |
| Blocked / not run | Missing prerequisites or no execution evidence |

Track source/build/execution evidence independently (e.g. registered + partial + guest-tested subset). Do not replace the repository's maturity enum; this is a finer-grained coverage view. Publish separate numerators for registered, guest-verified required options, explicitly excluded and blocked. Unknown evidence is not success. The upstream denominator and chosen workload denominator must be visible. CI should reject drift, unresolved numbers, missing evidence, unreviewed removal of previously verified semantics, and unsupported operations returning false success. Use generated reports as build artifacts; no hand-edits of generated ABI files.

## Verification and performance gates

- Native ABI: `python3 tools/abi/syscall_abi.py --check`; positive/negative rights, bad/stale handles, invalid addresses, overflow and malformed carrier tests.
- Layer and agent gate: `python3 tools/agents/verify.py --changed-files <files>`, plus `python3 tools/lint/check_layer_references.py`.
- Canonical QEMU: `python3 tools/run_qemu_matrix.py --headless --smoke --all-arch`; cross-core changes require `python3 tools/agents/verify.py --smp-smoke --changed-files <files>` and actual online counts.
- Linux: four Linux-personality architecture targets (x86_64, ARM64, RV64, ARM32), same unmodified test on actual Linux, glibc/musl and 32-bit time64; distinguish toolchain BLOCKED from FAIL. Android and Windows get separate guest acceptance gates before compatibility claims.
- Benchmark with existing comparison tools (`tools/bench/run_arch_comparison.py`, `tools/bench/run_bench_diff.py --suite linux`): compare Native, Linux personality and actual Linux on matched ISA/CPU/model; add Bionic/NT/POSIX comparisons only for equivalent semantics and runnable peers. MPU compare suitable RTOS, not Linux. Record median, p95/p99, instruction counts, memory, CPU migration/IPC, page faults, TLB and energy when measurable. Measure local/remote, fast path and contended path, GP/RT/MIX separately.
- Every new feature must show native-only image footprint and compatibility-disabled behavior; RT tests include budget/affinity, bounded waits and priority inversion. QEMU is evidence of behavior, not a proven bound on physical latency.

The milestone is a useful, secure workload per profile, not an arbitrary percentage of syscall numbers.
