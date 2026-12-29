# BH-AUTO-002A Native CAN Manager Runtime and Capability Integration

## Outcome

This change hardens the CAN manager's message-dispatch boundary and adds host regression coverage, but does **not** activate the production native CAN service. Production startup and device communication remain blocked by shared runtime, capability, and driver-binding gaps. The CAN subsystem must not be described as production-ready on this evidence.

## Implemented

- Request dispatch reads authenticated identity and authority only from the kernel receive envelope. It checks envelope version/size, sender identity, boot session, service incarnation, device authority type, operation rights, capability validation result, owner principal, scope, and reply-capability/message correlation.
- Generic kernel rights have an explicit service policy: `READ` maps to subscribe and diagnostic queries, `WRITE` to frame transmission, and `EXECUTE` to loopback and gateway-rule installation. The request payload's client ID cannot grant or select another client's identity.
- Client ownership is retained as a 64-bit process-object ID.
- Replies use the receiver-local reply capability. Transferred reply and authority capabilities are closed through generic capability invocation (not endpoint-only close), with a bounded retry list for timeout/busy failures; exhaustion or an unrecoverable close failure is surfaced as a service error.
- The host regression exercises authenticated registration, subscription/unsubscription, 64-bit identity separation, forged client IDs, denied rights, wrong authority type, stale/revoked authority, owner mismatch, boot/incarnation mismatch, malformed correlation, missing reply authority, unbound transmit backend, and deferred capability release.
- The envelope retains its existing 96-byte layout. The device authority type constant identifies the already-transferred kernel device type; no new syscall or wire field was added.

## Confirmed blockers

1. `bharat_cap_validate()` returns `BHARAT_CAP_UNSUPPORTED` unless a resolver is registered. The current CAN manager has no production device-authority resolver, so production requests fail closed. Host success uses only the capability library's test backend.
2. The current kernel receive path emits a zero message ID without setting `BH_IPC_ENVELOPE_F_MESSAGE_ID`. The service tolerates that existing state by using the message header ID only as a response-correlation echo; the header is never used as authority.
3. `bharat_user_startup_t` supplies a boot session and optional seeded receive endpoint, but not the trusted service process ID or service-incarnation ID required by the common service runtime. CAN manager startup reports failure and does not report `READY` or enter a receive loop. No identity values are synthesized.
4. Kernel policy does not currently provide the CAN operations' `READ`/`WRITE`/`EXECUTE` device rights through the existing device-capability transfer path. Resolving this requires reviewed shared capability-policy work outside this CAN-only change.
5. `can_service_init()` leaves the transmit callback unset. The kernel-owned `virt_can` controller has no production userland device-manager binding, and the CAN service has no native receive-frame delivery endpoint. The tests verify that transmission fails instead of reporting false success.
6. Current service-scoped authority is not per-controller; process-exit subscription cleanup and controller-specific authority are not implemented.

## Verification evidence

| Gate | Command | Status | Evidence |
|---|---|---|---|
| Focused CAN / vehicle / ISO-TP / UDS host tests | `cmake --build --preset host-test --target test_isotp_host test_can_service_runtime test_vehicle_sensor_time test_vehicle_signals test_uds_host -j2 && ctest --preset host-test -R '^host_test_(can_service_runtime|vehicle_sensor_time|vehicle_signals|isotp_host|uds_host)$' --output-on-failure` | PASS | 5/5 passed, including the updated generic-capability close and cleanup retry paths |
| Sanitizers | GCC host compile of `test_can_service_runtime.c` with `-fsanitize=address,undefined`, then execute | PASS | Test exited successfully with no sanitizer report |
| DBC generator | `python3 -m pytest tools/vehicle/tests/test_dbc_codegen.py -q` | PASS | 24 passed |
| Changed-file verifier | `python3 tools/agents/verify.py --changed-files core/services/can/can_service.h core/services/can/canmgr/main.c core/services/can/canmgr/subscriptions.c interface/include/bharat/uapi/ipc/envelope.h quality/tests/host/CMakeLists.txt quality/tests/host/test_can_service_runtime.c docs/architecture/CONTRACTS.md docs/adr/ADR-012-can-subsystem-architecture.md docs/reviews/BH-AUTO-002A-NATIVE-CANMGR.md` | PASS | Repository verifier returned “Verification PASSED” |
| CMake dependency linter | `python3 tools/lint/check_cmake_dependencies.py` | FAIL | Reports existing unrelated `kernel.elf -> bharatos_personality_abi_windows` kernel/personality boundary violation; this change does not touch that dependency |
| Full host-test preset build | `cmake --build --preset host-test -j2` | BLOCKED | Unrelated `test_user_image_loader_mmu` link requires missing Clang 18 ASan runtime archives; the focused changed test targets built successfully |
| Syscall ABI | `python3 tools/abi/syscall_abi.py --check` | PASS | Syscall ABI lock passes; no syscall changes |
| Environment | `./nirmaan doctor` | BLOCKED | QEMU 8.2 lacks `mps3-an536` for the ARM32 MPU target; all listed cross-compilers are available |
| Five-target QEMU matrix | `python3 tools/run_qemu_matrix.py --headless --smoke --all-arch` | PASS | All five canonical targets emitted required boot markers: x86_64, ARM64, ARM32 MMU-Lite, RISC-V64, and RISC-V32 |
| Automotive target build | `./nirmaan build --target-yaml delivery/targets/qemu/arm64_automotive_headless.yaml --build-only` | PASS | Target builds, but its resolved service manifest does not include canmgr |
| Native automotive runtime | `./nirmaan resolve --target delivery/targets/qemu/arm64_automotive_headless.yaml` | BLOCKED | Resolved services omit canmgr; trusted startup identity, production device authority/backend, and native receive delivery are unavailable |
| Diff whitespace | `git diff --check` | PASS | No whitespace errors |

No hardware qualification, real-time guarantee, or ISO conformity claim is made.

## Footprint and limits

- CAN manager client slots: 16; subscription slots: 64; gateway rules: 32.
- Deferred transferred-capability release storage: 32 handles (two per client slot). The service surfaces exhaustion rather than dropping a handle silently.
- `canmgr` has no hardware backend callback or receive queue in this change; there are no production queue/statistics measurements to report.
- Authorization performs one `bharat_cap_validate()` call for each generic right claimed by a request (one to three calls). No timing benchmark was run.
- Production executable size and complete runtime mutable-memory footprint were not measured because native startup remains blocked.

## Scope and trust impact

Modified areas are the CAN manager dispatch/client identity, the IPC envelope authority-type constant, the focused host-test target, and CAN architecture/review documentation. Kernel, driver, syscall, bootstrap, and envelope layout changes are deliberately excluded. Host authorization tests use a test-only resolver and are not evidence of production capability authority.
