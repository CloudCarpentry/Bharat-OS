# BH-AUTO-002B Native Virtual CAN Backend, Receive Pipeline and Client Lifecycle

## Outcome

This change connects the existing CAN manager logic to the existing `virt_can`
controller through a bounded host-side backend adapter. The test scenario
demonstrates filtered delivery, DBC signal decoding, ISO-TP multi-frame
reassembly and a read-only synthetic UDS DID response. It is **host simulation
only**. No native CAN service start, authenticated native frame exchange or
physical CAN operation is proven.

![BH-AUTO-002B host pipeline and native integration blockers](../diagrams/BH-AUTO-002B-can-virtual-pipeline.svg)

## Implemented

- Added a service-owned backend binding and a bounded receive pump (16 frames
  per call). Each frame is checked before routing.
- Added 16 authenticated-owner client slots, each with a four-frame RX queue.
  Filter matching is bounded; overlapping filters for one client enqueue at
  most one copy. A full client queue increments that client's drop count and
  does not stop delivery to other clients.
- Added owner-checked receive/release helpers. Client IDs carry a slot and a
  non-wrapping generation; service reset clears queued frames/subscriptions but
  preserves generations so stale IDs do not become valid again.
- Routed backend stats through controller statistics and included service-side
  invalid RX/TX and client queue drops with saturating accounting.
- Hardened `virt_can` lifecycle, loopback/listen-only behavior, filter
  validation, bounded 128-frame queue, stop/bus-off stale-frame flushing and
  explicit bus-off recovery. A frame rejected by the simulated controller is
  reported as a failed submission, not a successful discard.
- Kept the existing CAN class driver and `can_frame_t` ABI unchanged. No CAN
  IPC opcode or permanent wire layout was added.
- Added `host_test_can_virtual_pipeline`, using the real service, virtual
  controller, ISO-TP, UDS and generated battery DBC catalogue sources. It
  checks filtered/deduplicated delivery, authenticated owner isolation,
  queue overflow, malformed input, missing-CF timeout, ISO-TP/UDS transfer,
  stale handles, release/reuse, service reset and backend recovery.

The host adapter invokes the registered virtual controller callback directly
and keeps its simulator counters. This is deliberately not represented as a
native IPC or production device-manager adapter.

## Native integration blockers

The ARM64 automotive target builds, but its resolved service composition
contains `namesvc`, `process_manager` and `vm_test_client`, not `canmgr`. The
shared runtime and authority blockers recorded in
[`BH-AUTO-002A`](BH-AUTO-002A-NATIVE-CANMGR.md) still apply:

1. Startup does not provide the trusted CAN service process/incarnation
   identity required by the authenticated service runtime.
2. The production CAN device-capability resolver/policy is unavailable; the
   manager must remain fail-closed rather than synthesizing authority.
3. No production userland binding connects a device-manager-owned controller
   to the service backend. The `libcan_client` added by BH-AUTO-002C has a
   native IPC adapter, but it intentionally returns `BH_ERR_NOT_SUPPORTED`
   until endpoint capability and approved transport wiring exist.
4. The CAN request dispatcher has no receive-delivery IPC operation or wire
   response for queued frames. The receive/release helpers added here are
   internal service APIs used by the host scenario; the SDK's native adapter
   does not currently connect them.
5. Automatic process-exit and capability-revocation notifications do not
   currently drive CAN client cleanup. Explicit owner-checked release and
   service reset are implemented; automatic cleanup remains blocked on shared
   runtime support.

Consequently, no separate native sender/receiver applications or unauthorized
native-client QEMU check can run. The five-architecture desktop smoke matrix
does not qualify this CAN path.

## IPC capacity assessment

The structures were compiled with Clang for all five target ABIs. The
authenticated receive envelope is delivered out-of-band by the current IPC
receive API; it is not added to the service payload below.

| Structure | x86_64 | ARM64 | ARM32 | RISC-V64 | RISC-V32 |
|---|---:|---:|---:|---:|---:|
| `can_frame_t` | 88 B | 88 B | 88 B | 88 B | 88 B |
| `can_ipc_request_t` | 104 B | 104 B | 104 B | 104 B | 104 B |
| `can_ipc_response_t` | 88 B | 88 B | 88 B | 88 B | 88 B |
| IPC contract header | 56 B | 56 B | 56 B | 56 B | 56 B |
| Authenticated receive envelope (out-of-band) | 96 B | 96 B | 96 B | 96 B | 96 B |

The current endpoint ceilings are 64 B for RTOS, 128 B by default and 256 B
for NUMA-aware IPC. After the 56-byte contract header, their corresponding
payload budgets are 8 B, 72 B and 200 B. A complete CAN request plus header is
160 B; a response plus header is 144 B. Thus neither fits the RTOS or default
contract payload, while both fit the 256-byte NUMA-aware envelope. Even a
Classical CAN frame plus the header is 144 B. No global IPC limit was raised.

A future native contract needs architecture review: use the existing authorized
shared-memory capability path for bulk/CAN-FD frame data, or approve a
versioned compact CAN-specific payload for supported inline operations. No
generic shared-memory transport is duplicated here. Current CAN service
operations do not yet use either path.

## Footprint and runtime measurements

`can_frame_t` is 88 B. Each receive queue reserves `4 × 88 = 352` B; 16 client
queues reserve 5,632 B of frame storage. The virtual bus ring reserves
`128 × 88 = 11,264` B. These are bounded static buffers, not dynamic
allocations.

The following are sums of individual `-Os -ffreestanding` object sections,
not a linked product image; no link-time dead-code elimination, runtime stack
or libc footprint is included. The object set contains the CAN controller
class (unchanged), virtual controller, manager/subscriptions, gateway,
diagnostics, CAN filter, ISO-TP, UDS, vehicle-signal decoder and build-generated
battery catalogue. The `canmgr` source was also separately compiled for each
target with its normal startup code, but it was not linked or run natively.

| Architecture | `.text` | `.rodata` | `.data` | `.bss` / mutable static |
|---|---:|---:|---:|---:|
| x86_64 | 23,252 B | 2,036 B | 0 B | 114,120 B |
| ARM64 | 18,800 B | 1,300 B | 0 B | 114,112 B |
| ARM32 | 17,608 B | 712 B | 0 B | 114,040 B |
| RISC-V64 | 11,956 B | 804 B | 0 B | 114,104 B |
| RISC-V32 | 13,316 B | 744 B | 0 B | 114,032 B |

Most static RAM in the combined object set comes from the unchanged class
driver's fixed arrays sized for eight controllers; this pipeline does not
modify those limits. The manager subscriptions use 7,744 B of BSS on x86_64,
including the 5,632 B client frame queues. The `virt_can` object uses 11,432 B
of BSS, including its 11,264 B frame ring. These figures are material for
small ARM32/RV32 RTOS profiles and are not a recommended tiny-device budget;
a reduced-capacity profile requires a separate approved driver/resource
configuration.

The host scenario ran 101 TX/poll/receive iterations. One observed
un-sanitized run measured p50 491 ns, p95 551 ns and p99 581 ns for that
host-side path, with max client depth 4 and two drops for the deliberately
slow client. These are host observations only, not a target latency guarantee
or hard-real-time claim.

## Verification evidence

| Gate | Command | Status | Evidence / blocker |
|---|---|---|---|
| CAN/ISO-TP/UDS/vehicle host regressions | `cmake --build --preset host-test --target test_can_virtual_pipeline test_can_busoff_recovery test_can_gateway test_can_subscriptions test_can_client_sdk test_multi_ecu_sim -j2 && ctest --test-dir build/host-test -R 'can|isotp|uds|vehicle|multi_ecu' --output-on-failure` | PASS | 11/11 tests passed on the rebased tree, including the BH-AUTO-002C SDK and multi-ECU scenarios. |
| Simulated ECU demonstration | `./build/host-test/bharat_tests/host/test_can_virtual_pipeline` | PASS | Emits `CAN_VIRTUAL_ECU_DEMO: PASS (host simulation; not native IPC or hardware)`; reconstructs the synthetic serial DID response. |
| Sanitizers | GCC 13 host build of the pipeline target with `-fsanitize=address,undefined`, then run with leak detection and halt-on-error | PASS | The instrumented executable completed without ASan/UBSan diagnostics. The Clang `host-test-asan` preset itself is unavailable because its Clang ASan runtime archives are absent. |
| DBC generator regression | `python3 -m pytest tools/vehicle/tests/test_dbc_codegen.py -q` | PASS | 24 passed; demo catalogue is generated under `build/`. |
| Implementation maturity inventory | `python3 tools/check_implementation_maturity.py --profile DEVELOPMENT --allow TEST_ONLY --allow STUB` | PASS | 26 production/runtime declarations checked; host-only simulation is documented as test evidence, not declared as a production subsystem maturity claim. |
| Syscall ABI | `python3 tools/abi/syscall_abi.py --check` | PASS | ABI lock clean; no syscall or permanent CAN contract changed. |
| Changed-file verifier | `python3 tools/agents/verify.py --changed-files core/drivers/devices/virt_can/virt_can.c core/drivers/include/drivers/can/virt_can.h core/services/can/can_service.h core/services/can/canmgr/main.c core/services/can/canmgr/subscriptions.c core/services/can/cangw/gateway.c core/services/can/candiag/diag_service.c examples/vehicle/battery_virtual.mapping.json quality/tests/host/CMakeLists.txt quality/tests/host/services/test_can_busoff_recovery.c quality/tests/host/services/test_can_gateway.c quality/tests/host/services/test_can_subscriptions.c quality/tests/host/services/test_can_virtual_pipeline.c interface/contracts/implementation_maturity.json docs/reviews/BH-AUTO-002B-NATIVE-CAN-BACKEND.md docs/diagrams/BH-AUTO-002B-can-virtual-pipeline.svg docs/roadmap/industries/automotive.md` | PASS | Every applicable agent verification gate passed. |
| Layer references | `python3 tools/lint/check_layer_references.py --strict --baseline tools/lint/baselines/layer_references.allowlist` | PASS | 0 violations across 3,778 files. |
| CMake dependencies | `python3 tools/lint/check_cmake_dependencies.py` | FAIL | Existing unrelated `kernel.elf -> bharatos_personality_abi_windows` layer violation. |
| Freestanding object compile and size | Clang `--target=<triple> -Os -ffreestanding -fno-builtin -std=c11 -Wall -Wextra` on the listed source set; separate normal `canmgr/main.c` compile | PASS | All five architecture triples compiled; no link or execution of the CAN manager. |
| QEMU x86_64 | `python3 tools/run_qemu_matrix.py --headless --smoke --all-arch` | PASS | `x86_64_desktop_headless`: `BOOT_PASS`. |
| QEMU ARM64 | Same five-target command | PASS | `arm64_desktop_headless`: `BOOT_PASS`. |
| QEMU RISC-V64 | Same five-target command | PASS | `riscv64_desktop_headless`: `BOOT_PASS`. |
| QEMU ARM32 | Same five-target command | PASS | `arm32_mmu_lite_headless`: `BOOT_PASS`. |
| QEMU RISC-V32 | Same five-target command | PASS | `riscv32_mmu_lite_headless`: `BOOT_PASS`. |
| Automotive target build | `./nirmaan build --target-yaml delivery/targets/qemu/arm64_automotive_headless.yaml --build-only` | PASS | ARM64 automotive target builds. |
| Automotive composition / native exchange | `./nirmaan resolve --target delivery/targets/qemu/arm64_automotive_headless.yaml` | BLOCKED | Resolved services omit `canmgr`; native authority, device binding and RX endpoint are unavailable. |
| Environment doctor | `./nirmaan doctor --json` | BLOCKED | Required five QEMU emulators and cross compilers are available; QEMU 8.2 lacks `mps3-an536` for the additional ARM32 MPU targets. This does not block the canonical five-target matrix above. |
| Diff whitespace | `git -c core.whitespace=cr-at-eol diff --check` | PASS | Uses the tracked CRLF convention of `implementation_maturity.json`; no patch whitespace errors. |

No physical CAN, native IPC, automotive safety, ISO conformity or hardware
qualification is claimed.

## Scope and diff hygiene

Changes are limited to CAN manager/backend service code, the virtual CAN
device, host CAN tests/demo, its DBC mapping, maturity evidence and automotive
documentation. The class CAN driver, `can_frame_t` layout, kernel, architecture,
syscall ABI, IPC wire layouts and IPC payload ceilings are unchanged. Generated
catalogue files and cross-build objects remain under the ignored `build/`
directory; no third-party files are modified.
