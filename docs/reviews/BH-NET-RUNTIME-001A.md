---
title: "BH-NET-RUNTIME-001A / BH-IND-003D2A Authenticated Native Network Service and Profile-Aware Transport"
status: Active
owner: Networking Working Group
last_updated: 2026-12-29
tags:
  - docs
  - reviews
  - networks
  - ipc
  - security
see_also:
  - BH-NET-STREAM-001.md
  - ../protocols/mqtt.md
  - ../../core/services/netstack/TCP_FEATURE_STATUS.md
---

# BH-NET-RUNTIME-001A / BH-IND-003D2A

Authenticated native netstack service dispatch, profile-aware transport
proposal, bounded runtime loop, and host loopback milestone.

## 1. Scope and Authority

Authoritative data plane remains `core/services/netstack/`; no new network
service or TCP/IP stack was added. No kernel, arch, scheduler, allocator, DMA,
IOMMU/TLB, capability, syscall number, personality, CAN/ISO-TP/UDS, SBOM,
security tool, product builder, board, linker, driver, or CI files were changed.

Changed/added service files:

- `core/services/netstack/src/netstack_auth.[ch]` — envelope validation and
  explicit network-service authority mapping.
- `core/services/netstack/src/netstack_transport.[ch]` — draft compact
  control-plane dispatcher and shared-buffer metadata translation.
- `core/services/netstack/src/netstack_transfer.[ch]` — bounded transfer-slot
  validation, ownership, bounds, revocation, and stale-token rejection.
- `core/services/netstack/src/netstack_runtime.[ch]` — startup identity,
  explicit initialization, bounded event-loop step, timer-deadline wait.
- `core/services/netstack/src/netstack_ipc.[ch]` — 64-bit caller ownership
  (prevents truncation collisions); no wire struct change (280/276 bytes).
- `core/services/netstack/src/loopback.[ch]` — opt-in bounded deferred delivery
  queue to prevent synchronous loopback re-entrancy in the service loop.
- `core/services/netstack/src/tcp.[ch]` — next-timer-deadline/wait helpers.
- `core/services/netstack/src/main.c` — startup identity check, endpoint
  registration, READY only after initialization, bounded authenticated loop.
- `quality/tests/host/test_netstack_ipc_profile.c` — per-profile payload tests.
- `quality/tests/host/test_netstack_native_service.c` — authenticated dispatch,
  security, startup, bounded loop, timer and loopback stream tests.
- `quality/tests/host/CMakeLists.txt`,
  `core/services/netstack/CMakeLists.txt` — test/build registration.

No permanent interface/ UAPI ABI was added or changed. The compact transport in
`netstack_transport.h` is marked **draft/proposed** in service-local headers and
requires owner approval before it becomes a locked interface contract.

## 2. IPC Message-Size Incompatibility (Reproduced)

Authoritative ceilings from `interface/include/bharat/uapi/ipc/contract.h`:

| IPC configuration | Endpoint payload max | Contract header | Usable contract payload | Legacy request 280 B | Legacy response 276 B |
|---|---:|---:|---:|---|---|
| RTOS (`Profile_RTOS`) | 64 B | 56 B | 8 B | Does not fit | Does not fit |
| Default (GP/MIX, Full MMU, MMU-Lite, MPU, ARM32/RISC-V 32) | 128 B | 56 B | 72 B | Does not fit | Does not fit |
| NUMA-aware (`FEATURE_NUMA_AWARE`) | 256 B | 56 B | 200 B | Does not fit | Does not fit |

Even without the 56-byte contract header, 280/276 bytes exceed every endpoint
payload ceiling. The same compile-time ceiling applies to MMU-Lite and MPU
targets; only the RTOS profile lowers it to 64 B. No global IPC limit, endpoint
table size, or kernel buffer was increased.

Automated evidence: `quality/tests/host/test_netstack_ipc_profile.c`, compiled
three times with `Profile_RTOS=1`, default, and `FEATURE_NUMA_AWARE=1`. Each
build asserts the profile ceiling, contract payload ceiling, legacy wire sizes,
and whether the draft compact messages fit. All three PASS:

- default: endpoint 128, contract payload 72, legacy 280/276, compact 28/24 fits.
- RTOS: endpoint 64, contract payload 8, legacy 280/276, compact 28/24 does not fit.
- NUMA-aware: endpoint 256, contract payload 200, legacy 280/276, compact fits.

## 3. Profile-Aware Transport Proposal (Draft, Needs Approval)

The control-plane/data-plane split follows the requested architecture. It reuses
existing IPC endpoints, capability delivery, shared-memory primitives
(`bh_shared_create/derive/map/send/wait/wake`), and the existing opcodes 1..8.

### 3.1 Control plane

Draft fixed layout in `core/services/netstack/src/netstack_transport.h`:

- Request body: 28 bytes (`netstack_compact_req_t`).
- Response body: 24 bytes (`netstack_compact_resp_t`).
- Message wire size: 56-byte contract header + body = 84 B request / 80 B
  response. Fits default (128 B endpoint = 72 B contract payload) and
  NUMA-aware (256 B = 200 B) ceilings.
- Reused operation numbers: `NETSTACK_OP_SOCKET_*` = 1..8. Draft additions:
  9 = `NETSTACK_OP_BUFFER_REGISTER`, 10 = `NETSTACK_OP_BUFFER_RELEASE`.
  These are draft numbers only and are not frozen until review.
- Request fields: `sock_id`, `port`, `data_len`, `flags` (protocol / backlog /
  buffer rights), `addr`, `generation`, `transfer_id`, `offset`, `buffer_cap`.
- Response fields: `status`, `sock_id`, `generation`, `peer_addr`, `peer_port`,
  `data_len`, `transfer_id`.

RTOS profile: the 64-byte endpoint ceiling leaves 8 bytes of contract payload,
which cannot carry the 28-byte compact control body. The service fails closed
for that profile instead of expanding global IPC limits. A follow-up RTOS design
must split control into an 8-byte body (opcode in the contract header plus
`sock_id/port/len/token` fields) and pass buffer descriptors through capability
transfer, or use a dedicated tightly-sized RTOS transport. It is **not**
implemented in this PR.

### 3.2 Data plane and bounded transfer buffers

- Data does not travel in the control message. A client registers a bounded,
  client-owned, capability-backed buffer (`BUFFER_REGISTER`) and receives a
  `transfer_id` token carrying (slot index, slot generation).
- Draft service model in `netstack_transfer.c`: max 8 slots, max 1024 bytes per
  slot (8 KiB static service buffer table). Single SEND/RECV chunk is bounded by
  the existing 256-byte IPC payload; larger writes are partial and require the
  client to advance `offset` with another request.
- Proposed shared-memory binding for the production adapter: client creates
  memory with `bh_shared_create`, derives a capability with only the needed
  read or write permission, transfers it with the request, and the service maps
  it into its owned transfer slot. Closing/revoking the derived capability ends
  access. The host fixture models this transfer capability check through a
  pluggable validator; the current `main.c` installs a fail-closed validator
  (default denied) until the kernel capability adapter is wired.
- Ownership: each slot records the full 64-bit owner identity and capability
  handle. Service copies validate capability liveness on every access, check
  slot owner == authenticated caller, check required direction
  (`READ` for SEND source, `WRITE` for RECV destination), and check
  `offset + len <= slot.size` with overflow rejection.
- Bounds: `uint32_t end = offset + len`; overflow or `end > size` returns
  `NETSTACK_IPC_ERR_INVALID` before socket data is consumed. RECV destination
  validation runs before the socket handler so a bad/revoked buffer cannot
  consume stream bytes.
- Capability lifetime and revocation: the service holds the received handle for
  the slot. Every use revalidates; a revoked/stale capability invalidates the
  slot and fails closed (`DENIED`, then `STATE` on reuse). `BUFFER_RELEASE`
  clears the slot and bumps slot generation so stale tokens cannot alias a new
  slot. Process exit is handled by kernel capability closure; the service also
  drops slots whose capability validation fails, and production cleanup must
  close any retained service-side handle.
- Stale descriptor rejection: token embeds 16-bit generation; mismatch returns
  `STATE`. Socket operations also retain the existing non-zero socket generation
  check.
- Synchronization and memory ordering: production mapping must use release
  stores for client request metadata and acquire loads in the service, plus
  `bh_shared_wait/wake` for completion. The service must copy descriptor fields
  into local stack memory once, validate the snapshot, and copy payload bytes;
  it must never re-read caller-modifiable metadata after validation. Current
  host fixture uses copied slots in service memory, so there is no shared
  writable metadata race; the production adapter must preserve this snapshot
  rule.
- Maximum memory per profile: default/NUMA control 28/24 bytes per message, one
  1024-byte slot per active transfer (8 slots = 8 KiB static table), existing
  512-byte RX ring per socket (32 sockets = 16 KiB). RTOS target design should
  use one 256-byte slot and no RX ring growth; not implemented. MPU targets must
  respect identity mapping, 64/128/256 KiB block granularity, region count, and
  RISC-V power-of-two mapping length; Full MMU (x86_64/arm64/riscv64) is the
  first runtime integration target.

## 4. Authenticated Dispatch

`netstack_auth_verify_envelope()` validates:

- envelope `version == V1` and exact `struct_size`;
- required fields: sender PID, sender process object, boot-session, authority
  capability, and (for these requests) reply-send capability;
- non-zero 64-bit sender PID/process object identity, boot-session equality,
  and service-incarnation equality when the trusted identity supplies one;
- authority object kind (endpoint service authority), non-zero handle, and
  capability validation via `bharat_cap_validate()` expecting
  `BHARAT_CAP_OBJ_SERVICE`, object id `BHARAT_SERVICE_NETSTACK`, service scope
  `BHARAT_SERVICE_NETSTACK`, and service-specific rights;
- owner-principal match against sender process object (spoof rejection);
- reply capability as `BHARAT_CAP_OBJ_ENDPOINT` with
  `BH_CAP_RIGHT_ENDPOINT_SEND`;
- explicit right mapping through `netstack_auth_map_rights()` from
  `NETSTACK_CAP_RIGHT_*` (bits 48..54) to `NETSTACK_RIGHT_*`. Generic kernel
  rights do not map to network permissions implicitly.

Socket ownership uses full 64-bit caller identities (`owner_id` is `uint64_t`)
and existing per-socket generation checks. The legacy `netstack_ipc_handle()`
wire layout stays 280/276 bytes and still rejects cross-client, stale-generation,
missing-right, oversized-payload and bad-port requests.

## 5. Startup and Bounded Service Loop

- `netstack_runtime_identity_from_startup()` reads trusted boot session and
  self-process capability from `bharat_runtime_get_startup()`. Missing or
  incomplete startup identity logs `NETSTACK: FAILED_MISSING_IDENTITY`, reports
  bootstrap FAILED, and exits. The current startup ABI does not provide a
  service incarnation id; the verifier accepts 0 as "not supplied" and checks
  equality when an adapter provides it (documented blocker).
- `netstack_runtime_init()` initializes socket table, IPC metadata, TCP
  retransmission state, and deferred loopback. Failure is reported explicitly.
- `main.c` creates the service endpoint, reports BOUND, registers
  `netstack`/`BHARAT_SERVICE_NETSTACK` in namesvc, then reports READY. External
  network readiness is separate: with the stubbed driver it logs
  `NETSTACK: EXTERNAL_NETWORK_BLOCKED` and `netstack_runtime_external_ready()`
  stays false.
- The loop waits on authenticated IPC with a finite timeout derived from
  `tcp_next_wait_ms()` (clamped to 10 ticks) when a timer is pending, or
  `UINT64_MAX` when idle with no timers. Each iteration runs one bounded
  `netstack_runtime_step()`: bounded deferred loopback drain (max 8 queued
  packets, budget capped at 64), optional bounded backend poll only when a real
  backend callback is bound, and due TCP timers. No unbounded busy polling.
- Deferred loopback is opt-in; existing synchronous loopback tests are
  unchanged. When enabled, queued delivery prevents synchronous TCP re-entry;
  queue overflow fails explicitly instead of dropping silently.

## 6. Loopback Milestone Evidence (Host Fixture)

`quality/tests/host/test_netstack_native_service.c` uses the actual
`netstack_native_dispatch()` -> `netstack_ipc_handle()` -> TCP state machine ->
loopback/ipv4 path with a host capability-validation fixture and host transfer
slots. It is **not** native kernel IPC or native QEMU evidence.

Covered through the authenticated service path:

- TCP listener/client create, bind, listen, connect through 127.0.0.1 loopback
  with deferred bounded delivery, and accept returning peer tuple.
- Stream send/receive, partial 64+36-byte receives, 300-byte payload split into
  256+44 partial sends, byte-for-byte verification.
- Explicit bounded backpressure failure with `data_len == 0`.
- Buffered data delivered before orderly EOF, then `NETSTACK_IPC_ERR_EOF`.
- Connection timeout while idle through bounded runtime steps.
- Bounded loopback queue (8), explicit overflow failure, budgeted drain.
- TCP retransmission timer progress while IPC is idle via
  `netstack_runtime_next_wait_ms()` and `netstack_runtime_step()`.

## 7. Regression Coverage Mapping

| # | Requirement | Evidence |
|---|---|---|
| 1 | IPC message sizes per profile | `test_netstack_ipc_profile_{default,rtos,numa}` PASS |
| 2 | Missing/malformed auth envelopes | `test_envelope_validation` (version, size, fields, identity, authority, reply) PASS |
| 3 | Unauthorized socket creation | `test_authority_and_ownership` (Eve lacks CREATE) PASS |
| 4 | Cross-client socket access | Same test: Bob closes Alice socket -> DENIED, 64-bit identities PASS |
| 5 | Stale generation tokens | Same test: wrong generation -> DENIED PASS |
| 6 | Unauthorized buffer access | `test_buffer_security`: Bob read/release Alice token -> DENIED PASS |
| 7 | Out-of-bounds buffer offsets | Same test: 60+8 > 64, 0+65 > 64, 0xFFFF+2 wrap -> INVALID PASS |
| 8 | Revoked transfer capabilities | Same test: revoked cap -> DENIED then STATE PASS |
| 9 | Invalid reply capabilities | `test_envelope_validation` bad reply cap / missing field -> DENIED PASS |
| 10 | Startup with missing identity | `test_startup_identity`: null startup, zero boot session/cap, runtime init fail PASS |
| 11 | Bounded event-loop behavior | `test_timer_progress_bounded_loop`: queue cap, budget clamp/drain PASS |
| 12 | TCP timer progress while idle | Same test and timeout section: wait_ms finite, step produces retransmission/timeout PASS |
| 13 | Loopback connection establishment | `test_loopback_native_stream` PASS |
| 14 | Stream send/receive | Same test byte-exact 100-byte and 300-byte transfers PASS |
| 15 | Backpressure and partial transfer | Same test partial 256+44 send/64+36 recv and explicit bounded failure PASS |
| 16 | Peer closure and EOF | Same test buffered data then `NETSTACK_IPC_ERR_EOF` PASS |
| 17 | Unbound network backend | `test_startup_identity`: external_ready false; backend without poll callback rejected PASS |
| 18 | Existing network/MQTT regressions | Existing stream/IPC/TCP/DHCP+DNS/boundary and MQTT codec/stream/client suites PASS |

## 8. Verification Evidence

Host environment: Linux x86_64, GCC 13.3.0. Focused tests were compiled directly
because the shared host CMake tree was not fully configured in this environment.

| Check | Command (summary) | Result |
|---|---|---|
| Profile payload contract tests | gcc three profile builds of `test_netstack_ipc_profile.c`; run all | PASS |
| New authenticated service/loopback suite | gcc `test_netstack_native_service.c` + netstack/auth/transfer/runtime/cap sources; run | PASS |
| Existing stream/IPC/TCP regressions | gcc + run `test_netstack_ipc`, `test_netstack_stream`, `test_netstack_tcp` | PASS |
| Existing DHCP/DNS/TCP and boundary | gcc + run `test_netstack_dhcp_dns_tcp`, `test_netstack_boundary` | PASS |
| MQTT host regressions | `bash quality/tests/host/protocols/mqtt/run_host_tests.sh` | PASS |
| ASan/UBSan | `test_netstack_native_service` and `test_netstack_stream` with `-fsanitize=address,undefined` | PASS |
| Native/cross toolchain build | not run: generated headers and embedded toolchains unavailable here | BLOCKED |
| `main.c` full build | syntax check reached generated `bharat/uapi/syscall/generated/numbers.h`; build requires canonical configured build | BLOCKED |
| Native service startup in QEMU | not run (no built image in this environment) | BLOCKED / NOT RUN |
| Authenticated native IPC | host fixture only; real kernel envelope/cap resolver not executed | NOT RUN |
| Native software loopback | host fixture only; real kernel IPC + service process not executed | NOT RUN |
| External NIC communication | virtio-net remains stubbed | BLOCKED / NOT RUN |
| MQTT broker interoperability | no native transport endpoint/broker run | BLOCKED / NOT RUN |

Exact retained host commands:

```bash
INC="-Icore/services/netstack/src -Iinterface/include -Iinterface/uapi -Icore/lib/runtime/include -Icore/lib/cap/include -Icore/lib/ipc/include -Icore/lib/include"
gcc -std=c11 -Wall -Wextra -UNDEBUG $INC -DTEST_EXPECTED_ENDPOINT_MAX=128 -DTEST_EXPECT_COMPACT_FITS=1 quality/tests/host/test_netstack_ipc_profile.c -o /tmp/test_prof_def
gcc -std=c11 -Wall -Wextra -UNDEBUG $INC -DProfile_RTOS=1 -DTEST_EXPECTED_ENDPOINT_MAX=64 -DTEST_EXPECT_COMPACT_FITS=0 quality/tests/host/test_netstack_ipc_profile.c -o /tmp/test_prof_rtos
gcc -std=c11 -Wall -Wextra -UNDEBUG $INC -DFEATURE_NUMA_AWARE=1 -DTEST_EXPECTED_ENDPOINT_MAX=256 -DTEST_EXPECT_COMPACT_FITS=1 quality/tests/host/test_netstack_ipc_profile.c -o /tmp/test_prof_numa
gcc -std=c11 -Wall -Wextra -UNDEBUG -DBHARAT_HOST_TEST=1 $INC quality/tests/host/test_netstack_native_service.c core/services/netstack/src/{checksum,icmp,ipv4,loopback,netbuf,netstack_auth,netstack_ipc,netstack_runtime,netstack_transfer,netstack_transport,socket_table,tcp,udp}.c core/lib/cap/src/cap_validate.c -o /tmp/test_native_service
bash quality/tests/host/protocols/mqtt/run_host_tests.sh
```

Canonical QEMU/native commands for a configured environment (not run here):

```bash
python3 tools/run_qemu_matrix.py --headless --smoke --all-arch
python3 tools/agents/verify.py --changed-files <changed_files>
python3 tools/abi/syscall_abi.py --check
```

## 9. Runtime Blockers and Follow-Up

1. **Kernel authority resolver in production.** `netstack_auth.c` calls
   `bharat_cap_validate()`; production must register a trusted capability
   authority resolver for the netstack service (currently the default
   `cap_validate` path fails closed with `BHARAT_CAP_UNSUPPORTED`). `main.c`
   validates envelopes but cannot succeed until the resolver and a real netstack
   service capability are supplied.
2. **Shared-memory transfer capability adapter.** `main.c` installs a
   fail-closed transfer checker; a production adapter must map received memory
   capabilities to `netstack_transfer` slots and handle revocation/process
   exit cleanup. Host tests use a fixture validator.
3. **Service incarnation identity.** The current startup ABI has no service
   incarnation id. Startup identity covers boot session and self-process
   capability; incarnation verification works if a trusted adapter supplies it.
4. **RTOS 64-byte endpoint transport.** Compact 28/24-byte control messages do
   not fit the 8-byte RTOS contract payload. RTOS requires the documented
   smaller split design; it fails closed today instead of silently disabling
   protection.
5. **Real network backend.** `netstack_stubs.c` virtio-net functions remain
   no-ops. `main.c` does not claim external readiness. Real virtio-net RX/TX is
   a separate follow-up.
6. **Native runtime execution.** No QEMU target YAML was found that launches the
   netstack service with an IPC client; native service startup, native socket
   IPC, native loopback, and MQTT broker interoperability remain NOT RUN until
   the build/QEMU environment and target wiring exist. Host tests are clearly
   distinguished from native runtime evidence.
