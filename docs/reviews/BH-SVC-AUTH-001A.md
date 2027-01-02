# BH-SVC-AUTH-001A — Native service identity and authority audit

> This audit describes the state before BH-SVC-AUTH-P0-001C, which closed the gaps for
> the boot session, the service ID and the service incarnation in the kernel. See
> [ADR-056](../adr/ADR-056-native-service-identity-and-authority.md#what-the-kernel-provides).

## Outcome

**Native production authority and CAN IPC are BLOCKED.** The current
receive-envelope is kernel-authenticated for immediate sender provenance and
transferred-capability snapshots, but the production service resolvers do not
validate those capabilities. There is no generic userspace capability query,
no kernel-bound service incarnation, and no production CAN controller
capability binding. No kernel or permanent UAPI change is made here; the
proposed designs requiring architecture approval are in
[ADR-056](../adr/ADR-056-native-service-identity-and-authority.md).

The host change adds a focused test for the generic validator's default
no-adapter path. It is intentionally not described as proof of the production
service resolvers, which override that path today.

## Identity authority audit

| Value | Current source and trust | Gap |
|---|---|---|
| Process ID | Kernel receive provenance supplies `sender_pid`; launch and service APIs also carry user-space process IDs. `BH_PROCESS_OP_QUERY` returns process/thread information. | `bh_service_main()` trusts a nonzero caller-supplied `process_id`; its start-info is not derived from startup or kernel identity. |
| Process-object ID | Kernel constructs `sender_process_object_id` from the sending process object. `BH_PROCESS_OP_IS` can verify that a process capability names a supplied object ID. | The service's own process-object ID is not in the bootstrap record; `BH_PROCESS_OP_QUERY` does not return it. There is no generic capability descriptor query. |
| CSpace ID | Kernel receive provenance supplies the sender CSpace ID. | Not provided as trusted service startup identity and not checked by service runtime. |
| Boot session | Startup/bootstrap and init handoff structures carry a boot-session field. | `user_image_loader.c` writes `0x12345678`; init handoff substitutes `1` when its context value is zero. This is not a fresh kernel-issued boot identity. |
| Service ID | `bootstrap_launch.c` places the launch service ID in `bootstrap.flags`. | The common service runtime does not derive or authenticate it; callers supply `service_id`. |
| Service incarnation | Init handoff uses the service attempt count and sends it to servicemgr. Servicemgr stores the record. | The attempt count is not bound into the child startup record or kernel process object. The IPC provenance fields are emitted only when populated, and no producer was found assigning them. |
| Receive endpoint | Loader/launcher creates and supplies a child-local endpoint capability; the launch path later binds/replaces the initial endpoint values. | This proves endpoint possession, not the service identity, service-name claim, or restart incarnation. |
| Authority capability | Kernel installs a receiver-local transferred capability and includes type/rights in the receive envelope. Kernel invocation checks the handle's current generation/revocation state. | The envelope has no capability object ID, scope, owner, generation, or revocation state. Its snapshot is not persistent proof. |
| Reply-send capability | Kernel supplies a receiver-local reply capability in the envelope for the response path. | Must only be used for the current reply; it is not administrative authority and does not establish a reusable service binding. |

`bh_service_main()` rejects zero IDs but accepts any nonzero values supplied in
`bh_service_start_info_t`. Its cached servicemgr endpoint has no restart or
replacement path. Health updates are sent one-way; the service runtime does not
receive an authenticated binding response.

Servicemgr compares the kernel-provided sender PID with its tracked process ID,
but the health request's process ID, boot-session ID, and incarnation ID are
claims in the payload. It does not bind an authenticated sender process-object
ID to the launched instance. Its query API returns the service manager's
incarnation, but no trusted path delivers that value to the child.

## Capability and endpoint audit

| Component | Existing behavior | Production finding |
|---|---|---|
| `bharat_cap_validate()` | Uses a process-global test backend or registered resolver; without either it returns `BHARAT_CAP_UNSUPPORTED`. | Default is fail-closed, but it trusts resolver `allowed/status` output without verifying the descriptor fields. The test backend takes precedence over a resolver. |
| Process manager | `pm_envelope_resolver()` accepts any non-invalid handle of the expected abstract process type and ignores object ID, rights, and scope. | Not a production validator. The modern v1 dispatcher also calls spawn/query/terminate paths without the legacy `process_manager_authorize()` check. |
| Servicemgr | `servicemgr_envelope_resolver()` accepts any non-invalid handle of the expected abstract service type and ignores object ID, rights, and scope. | Not a production validator. Bootstrap capability probe is process-owner-local in the kernel and cannot serve as a cross-process descriptor query. |
| Namesvc | `namesvc_envelope_resolver()` accepts any non-invalid handle, ignores expected type/rights/scope, and reports sender PID or the numeric handle as owner. `namesvc_authorize()` is not called by `namesvc_ipc_handle_request()`. | Registration relies on the permissive resolver; a name/service-ID claim is not bound to a trusted launched process. Public lookup is intentionally unauthenticated. |
| Devmgr | Calls the common validator and checks the returned object type, rights, owner, and scope. | No production resolver was found; without one its dispatch denies. Host fixtures are mocks. |
| CAN manager | Requires authenticated envelope fields and calls the common validator for device and reply capabilities. Its production run loop exits with `CANMGR_BLOCKED` because trusted process/incarnation identity is absent. | No device/controller resolver or devmgr binding exists. `BH_IPC_AUTHORITY_TYPE_DEVICE` is documented as kernel `CAP_TYPE_ACCEL_DEVICE`; that is not a generic CAN controller capability. |
| `libcan_client` | Native transport returns `BH_ERR_NOT_SUPPORTED`. | No native CAN request/response or frame receive path is implemented. |

Supported kernel operations are narrower than a generic resolver:

- `BH_ENDPOINT_OP_PROBE` checks that an endpoint is still live; it does not
  return endpoint object identity, owner, rights, scope, or generation.
- `BH_PROCESS_OP_IS` checks a process capability against a supplied
  process-object ID. The kernel revalidates the capability during invocation,
  but the caller must already have an authenticated expected ID.
- `BH_BOOTSTRAP_OP_PROBE` checks bootstrap launch authority, but the kernel
  requires the bootstrap object to belong to the invoking process. It is not
  a cross-service capability introspection mechanism.
- No reviewed device/CAN operation validates a controller capability and
  controller binding for the CAN service.

These operations can support operation-specific authorization after identity
binding is designed; none alone supplies all the requested dimensions
(capability existence/type, object, rights, owner, scope, current generation,
revocation, and service/controller binding). The current production callbacks
must not be copied or treated as proof.

## IPC sizing and profile assessment

The `can_frame_t`, `can_ipc_request_t`, and `can_ipc_response_t` sizes below
were measured across the five canonical target ABIs in BH-AUTO-002B. The
health message was separately compiled freestanding with Clang for the listed
triples; this is compilation/layout evidence, not runtime execution.

| Structure | x86_64 | ARM64 | RISC-V64 | ARM32 | RISC-V32 | i386 ABI |
|---|---:|---:|---:|---:|---:|---:|
| `can_frame_t` | 88 B | 88 B | 88 B | 88 B | 88 B | — |
| CAN request | 104 B | 104 B | 104 B | 104 B | 104 B | — |
| CAN response | 88 B | 88 B | 88 B | 88 B | 88 B | — |
| `sm_req_health_update_t` | 72 B | 72 B | 72 B | 72 B | 72 B | 68 B |
| `sm_resp_health_update_t` | 4 B | 4 B | 4 B | 4 B | 4 B | 4 B |
| Contract header | 56 B | 56 B | 56 B | 56 B | 56 B | 56 B |
| Receive envelope (out of band) | 96 B | 96 B | 96 B | 96 B | 96 B | 96 B |

| IPC profile | Endpoint ceiling | Contract-header body budget | CAN request + header | CAN response + header | Health request + header |
|---|---:|---:|---:|---:|---:|
| RTOS | 64 B | 8 B | 160 B — no fit | 144 B — no fit | 124/128 B — no fit |
| Default GP/MIX, MMU-Lite, MPU | 128 B | 72 B | 160 B — no fit | 144 B — no fit | 124/128 B — fits at or below ceiling |
| NUMA-aware | 256 B | 200 B | 160 B — fits | 144 B — fits | 124/128 B — fits |

Health response plus the contract header is 60 B and fits RTOS. The health
request exactly consumes the default 128-byte endpoint on ABIs where its
structure is 72 B; it has no room for an added field. These calculations
include the 56-byte contract header and exclude the out-of-band receive
envelope. No global IPC limit should be raised.

BH-NET-RUNTIME-001A proposes 28/24-byte compact network control bodies and
bounded shared-buffer slots, but labels the production shared-memory adapter
as incomplete. No BH-NET-RUNTIME-001B report was found. CAN should reuse that
shared transport work only after its authority/lifetime contract is accepted;
it must not create a duplicate generic buffer registry.

## Native CAN vertical-slice result

The first native CAN request cannot safely proceed:

1. The manager's startup path rejects missing trusted process/incarnation
   identity; no kernel producer binds incarnation into process provenance.
2. The device authority type currently named by the receive envelope is an
   accelerator capability type, not a CAN-controller capability.
3. No production devmgr-to-CAN controller binding or controller operation is
   available.
4. CAN request/response bodies exceed RTOS and default inline budgets, and no
   approved compact/shared-buffer CAN transport is connected.
5. The native client adapter is explicitly unsupported.

`./nirmaan resolve --target delivery/targets/qemu/arm64_automotive_headless.yaml`
resolved only `namesvc`, `process_manager`, and `vm_test_client`; `canmgr` and
`servicemgr` are absent. The target builds successfully, but that build does
not launch the CAN manager. Accordingly, native CAN manager launch, separate
native client discovery, authenticated query, frame exchange, and
unauthorized-client rejection are **BLOCKED / NOT RUN**. Host CAN/ISO-TP/UDS
simulations remain host-only evidence; they are not native IPC evidence.

## Proposed architecture and ownership

Two viable designs and their trade-offs are specified in
[ADR-056](../adr/ADR-056-native-service-identity-and-authority.md). No design
is accepted here and no permanent interface is implemented.

Proposed work boundary:

- Claude with kernel/UAPI owners: process/endpoint identity binding, capability
  operation/provenance, kernel regression tests.
- Copilot: common userspace adapter and CAN consumer after the contract is
  accepted.
- Antigravity with service owners: init/service launch composition and
  cross-architecture native integration.
- Freebuff 1: existing reusable network/shared-buffer transport work; no
  duplicate transport in this task.
- Architecture review group: approve the lasting interface before code lands.

## Tests and verification

The new `host_test_cap_validate_incomplete_config` checks that absent a
registered authority resolver, forged/nonzero handles, mismatched expected
types, rights, object IDs, and scopes return `BHARAT_CAP_UNSUPPORTED`, and
common dispatch denies. This test does not exercise the weak static production
callbacks; those remain an explicit source-level blocker. Existing
process-manager, servicemgr, devmgr, and namesvc capability host tests use
mock/fake validation and are not native capability proof.

| Gate | Command | Status | Evidence / blocker |
|---|---|---|---|
| Focused capability test | `cmake --build --preset host-test --target host_test_cap_validate_incomplete_config -j2 && ctest --preset host-test -R '^host_test_cap_validate_incomplete_config$' --output-on-failure` | PASS | Built and ran 1/1 test. |
| ASan/UBSan | GCC host build of `test_cap_validate_incomplete_config.c` with `-fsanitize=address,undefined`; run with halt-on-error | PASS | Completed without sanitizer diagnostics. |
| Existing service host tests | `cmake --build --preset host-test --target test_process_manager test_servicemgr host_test_servicemgr_lifecycle host_test_servicemgr_harden test_devmgr -j2 && ctest --preset host-test -R '^(host_test_process_manager|host_test_servicemgr|host_test_servicemgr_lifecycle|host_test_servicemgr_harden|host_test_devmgr)$' --output-on-failure` | PASS | 5/5 existing host tests passed; mock-backed service evidence only. |
| Focused service capability binaries | `cmake --build --preset host-test --target test_process_manager_caps test_servicemgr_caps test_namesvc_ipc_caps test_devmgr_msg -j2` | SKIPPED | Process/servicemgr cap targets are explicitly skipped by their CMake files during cross-compilation; namesvc cap tests are not registered in this preset. |
| Agent verifier | `python3 tools/agents/verify.py --changed-files quality/tests/host/CMakeLists.txt quality/tests/host/test_cap_validate_incomplete_config.c docs/adr/README.md docs/adr/ADR-056-native-service-identity-and-authority.md docs/reviews/BH-SVC-AUTH-001A.md` | PASS | All applicable verifier gates passed; syscall ABI gate correctly reported no ABI changes. |
| Layer references | `python3 tools/lint/check_layer_references.py --strict --baseline tools/lint/baselines/layer_references.allowlist` | PASS | Zero violations across 3,794 files. |
| CMake dependencies | `python3 tools/lint/check_cmake_dependencies.py` | FAIL | Existing unrelated `kernel.elf -> bharatos_personality_abi_windows` layer violation. |
| Syscall ABI | `python3 tools/abi/syscall_abi.py --check` | PASS | ABI lock clean; no syscall/UAPI changes. |
| QEMU x86_64, ARM64, RISC-V64, ARM32, RISC-V32 | `python3 tools/run_qemu_matrix.py --headless --smoke --all-arch` | PASS | All five canonical targets emitted their required boot-contract markers. This is not native CAN qualification. |
| Automotive target resolve | `./nirmaan resolve --target delivery/targets/qemu/arm64_automotive_headless.yaml` | PASS | Resolve succeeded; composition contains `namesvc`, `process_manager`, and `vm_test_client`, but no `canmgr` or `servicemgr`. |
| Automotive target build | `./nirmaan build --target-yaml delivery/targets/qemu/arm64_automotive_headless.yaml --build-only` | PASS | ARM64 automotive image compiled; build is not a native service execution. |
| Native service identity/CAN IPC | Automotive target + real separate IPC client | BLOCKED | No trusted incarnation, production resolver, controller binding, or native client transport. |
| Environment | `./nirmaan doctor --json` | BLOCKED | Canonical five QEMU targets and cross-compilers available; QEMU 8.2.2 lacks `mps3-an536` for extra ARM32 MPU profiles |
| Parallel local review/CodeQL and modified-file secret scan | Tool discovery for `parallel_validation`, `code_review`, `codeql_checker`, and `secret_scanning` | BLOCKED | No local validation tool is available in this session; GitHub alert-list tools only read existing repository alerts. |

## Scope and diff hygiene

This task adds the authority-gap test and documentation only. It does not
modify kernel internals, syscall/UAPI contracts, IPC limits, CAN driver/frame
ABI, shared-buffer transport, or third-party files. No generated artifacts are
intended to be tracked.
