---
title: Native service identity, capability authority, and endpoint binding
status: Accepted
owner: Kernel and Services Working Group
last_updated: 2027-01-02
tags:
  - architecture
  - services
  - capabilities
  - ipc
see_also:
  - ADR-036-bootstrap-service-readiness.md
  - ADR-038-boot-payload-and-topology-authority.md
  - ../reviews/BH-SVC-AUTH-001A.md
---

# ADR-056: Native service identity and authority

## Context

Native services currently receive several distinct identity values from
different sources, and the launch path does not bind them into one
kernel-authenticated service incarnation. The receive envelope authenticates
the immediate sender process and describes transferred capability type and
rights, but it does not expose a capability object ID, scope, generation, or
revocation status. Existing user-space authority resolvers accept incomplete
metadata, while the generic validator has no production resolver by default.
(This describes the state before the decision.)

The result is that service startup, capability authorization, endpoint
discovery, and service restart cannot yet be joined into a complete production
trust chain. The CAN manager is a consumer of this shared gap, not an
appropriate place to invent a CAN-specific authority mechanism.

Two designs were compared. Design B was approved on 2026-12-31 with the four
additions below. The identity part and the yes/no operation are implemented, see
[What the kernel provides](#what-the-kernel-provides), and so are the checks in
`namesvc`, `process_manager` and `servicemgr`, see
[What the services check](#what-the-services-check). The native qualification is not.

## Decision

**Design B: operation-specific kernel checks and authenticated launch binding.**
Production native service authorization stays fail-closed until the runtime path
it needs is implemented. Test capability resolvers and host mocks are not
production evidence.

Avoid generic capability introspection. Bind boot session, service ID, and
incarnation to the process/endpoint at launch, and have the kernel provide the
sender process-object identity as it does today. Services use existing
operation-specific checks such as `BH_PROCESS_OP_IS` and
`BH_ENDPOINT_OP_PROBE`; resource services invoke the actual object operation
so the kernel checks type, rights, generation, and revocation at use time.
The device manager supplies a controller-specific capability operation and
binds the resulting controller identity to the CAN service.

Service-manager administration uses a dedicated transferred endpoint or
another explicitly delegated authority, rather than assuming a process-local
bootstrap capability can be probed from another process. Scope and service
binding remain service policy, derived from the authenticated launch record
and the actual capability object.

**Trade-offs:** This minimizes generic capability metadata exposure and avoids
using a query result as authority. It requires a safe, operation-specific
kernel operation for each resource type, plus a service startup/binding
handshake. It is less generic than Design A but keeps authorization close to
the operation that consumes authority.

### Additions to Design B

1. **The process object ID is the service incarnation.** The kernel stamps
   `sender_process_object_id` on every message. It must never be reused within a
   boot, so a restarted service always has a new one. The launcher records the ID
   of the process it started, and services compare that record with the envelope.
   The ID equals the process ID, a 64-bit number that only counts up: this is a
   contract. The boot session is a new value for each boot.
2. **One yes/no operation for objects that services own.** A name registration or
   a service record is no kernel object, so no kernel operation consumes its
   authority. The operation answers whether a received capability names the same
   object as one that the service holds, and has the required rights. It reveals
   nothing else. See [The same-object check](#the-same-object-check).
3. **Fast paths follow one rule**, see below.
4. **The permissive resolvers go.** `namesvc`, `process_manager` and `servicemgr`
   accepted any handle that was not invalid. They lost their resolvers in the change
   that gave them real checks.

### Fast paths

No use that begins after a revoke has reported success may succeed. A fast path
is allowed if the revoke itself ends it, and forbidden if the service would have
to notice the revoke.

| Fast path | Allowed | Reason |
|---|---|---|
| The kernel operation is the check | Yes | One system call does both |
| Holding an endpoint proves a role | Yes, for effects that end with the request | The right to send is checked for every message. One accepted just before a revoke may still be delivered |
| Working copy of a capability on the current CPU | Yes | A revoke ends the copies before it returns |
| Session that keeps a derived capability | Yes | The service keeps a handle, and each use is checked |
| Shared buffer mapped once | Yes | A revoke ends the mapping before it returns |
| Cached "allowed" result | No | Nothing clears it on a revoke |
| Permission with a time limit | No | It is stale authority until the limit |
| Revocation counter in shared memory | No | The revoke can come between reading it and acting |

- A revoke that returns `K_ERR_TIMEOUT` has not succeeded: a CPU may still hold a
  live copy. Repeat it, and do not reuse the object before it succeeds.
- An operation that has pinned the capability may finish. The revoke waits for it.
- A record that outlives its request, such as a registered name, keeps the
  capability it was made with. The service checks that capability again when the
  record is used, and drops the record if the check fails.
- Each fast path that is adopted needs a test that revokes during its use.

## What the kernel provides

| Value | Source | Cannot be |
|---|---|---|
| Boot session | `bh_boot_session_init()`, once before the first process | 0, or chosen by a program |
| Service incarnation | Object ID of the process, from a counter that never goes back | Used again within a boot |
| Service ID | The holder of the launch authority, when it starts the program | Changed by the program, inherited by `fork` or kept after `exec` |
| Service endpoint | Created for the process at its start, without the right to pass on receiving | Received from by another program |

The receive envelope reports the **sender's** boot session and, if the sender was
started as a service, the sender's incarnation. Both were 0 before, and the layout
is the same. A process without a service ID, such as a Linux process, is reported
without an incarnation. The values are read from the process object, so a program
that copies the startup page or the memory of a service gains nothing.

A service learns its own incarnation by sending itself a message. Giving it one in
the startup page would change a permanent layout and needs a review.

### How fresh the boot session is

The first source that the board has is used. The kernel prints which one.

| Source | Found on | May repeat |
|---|---|---|
| `BOOT_COUNTER` | No board yet. The hook is `hal_boot_counter_read()` | Only if the counter does |
| `CPU_RANDOM` | x86 with `RDRAND` | With a probability of 1 in 2^64 for two boots |
| `FIRMWARE_SEED` | Boards whose device tree has `/chosen/rng-seed` | If the firmware passes the same seed |
| `WALL_CLOCK` | x86 without `RDRAND` | If the clock was set back or stands still |
| `TIMER_ONLY` | Boards with none of these, such as the Cortex-M and ARM32 MPU targets | **Yes**: a board that starts in the same way each time can count the same |

The value tells boots apart. It is not a secret and no key may be made from it. With
`TIMER_ONLY`, do not rely on it to reject a record that was stored before a restart:
such a board needs a boot counter in persistent memory first.

### The same-object check

`BH_CAP_OP_SAME_OBJECT` (58) is an operation of `BH_SYS_CAPABILITY_INVOKE`. Its number
and its request were approved on 2027-01-02. The caller invokes it on a capability that
it holds, an endpoint or a process, and passes a `bh_cap_same_object_t` with the one that
it was given and the rights which that one must have.

| Answer | Meaning |
|---|---|
| `BH_OK` | Yes: both are live, name the same object, and the presented one has the rights |
| `BH_ERR_ACCESS_DENIED` | No. Another object or type, a missing right, revoked, used up, never valid and an endpoint that is closed all look the same |
| `BH_ERR_BAD_CAPABILITY` | The caller's own capability is not valid |
| `BH_ERR_NOT_SUPPORTED` | The caller's own capability is neither an endpoint nor a process |
| `BH_ERR_INVALID_ARGUMENT` | Wrong version, size or flags, `arg1` not 0, no right, or a right that the object type does not have |
| `BH_ERR_FAULT` | The request cannot be read |

- Both handles are looked up in the caller's own table, in one step under its lock. So a
  revoke comes before both or after both, and a handle that was closed and given out again
  in between cannot match.
- No revoke that has reported success before the call can lead to a yes. A revoke that ran
  out of time leads to a no as well, because the capability is not live.
- A yes is about this moment. Nothing is held after it. A record that outlives the request
  keeps the presented capability and asks again when it is used.
- A no is not written to the log, or a client could fill it.
- The call runs on the home CPU of the program and sends no message to another CPU.

## Alternative considered

**Design A: kernel-issued identity and bounded capability description.**

Bind a versioned service launch identity to the kernel process object. The
identity contains fixed-width process ID, process-object ID, CSpace ID, boot
session, service ID, service incarnation, and the service's receive endpoint.
The kernel supplies the corresponding authenticated provenance on each
receive. Add a bounded capability validation operation that reports the
receiver-local capability's type, object identity, effective rights, owner or
CSpace scope, generation, and revocation/liveness status.

The result is an authorization snapshot only. Any operation whose effect
outlives that check must still validate/pin the capability for the operation;
the snapshot must never be cached as proof after revocation.

**Trade-offs:** This provides a common userspace adapter and makes service
identity observable to existing middleware. It adds kernel and versioned
startup work, exposes capability metadata to the caller, and creates a
check/use race unless every resource operation remains kernel-mediated.
The operation must be bounded and fixed-width on 32-bit and 64-bit targets.

It was not chosen. Every operation would still need the check that Design B
makes, so the description only adds a system call and an answer that can be out
of date. For process, thread and HMEM capabilities `object_ref` is a kernel
address, so object identities that may be disclosed would have to be added.

## Compatibility and profile implications

- Preserve the 96-byte receive-envelope v1 layout. Any new fields require a
  versioned envelope or startup structure; do not silently extend v1.
- Use fixed-width fields and explicit size/offset assertions for 32-bit and
  64-bit ABIs. Do not encode a 64-bit incarnation in spare `flags` bits.
- RTOS, default/MMU-Lite/MPU, and NUMA endpoint ceilings remain 64, 128, and
  256 bytes. The 56-byte contract header leaves 8, 72, and 200 bytes,
  respectively. Do not raise global IPC limits.
- MPU and MMU-Lite consumers must receive capability authority through
  existing by-value IPC/capability transfer, not through shared pointers or
  assumptions about a full MMU.
- Keep bulk CAN/CAN-FD data out of control messages. Reuse an approved shared
  buffer transport if one is completed; the BH-NET-RUNTIME-001A transport
  sketch is not a production shared-buffer adapter.

## What the services check

| Service | Request | Who may do it | What the service keeps |
|---|---|---|---|
| `namesvc` | Register a name | A program that was started as a service, with a capability to a live endpoint that can be sent to. A name belongs to one start of a service, for all its versions, until its endpoint is gone | The capability to the endpoint, and the process object ID of the sender |
| | Unregister a name | The same start of the service, with a capability to the endpoint that it registered. To anybody else the name looks unknown | |
| | Look a name up | Everybody. The service asks the kernel each time whether the endpoint still exists, and forgets the name if not | |
| `process_manager` | Start a program | Who holds a capability to its endpoint | The process capability, and the process object ID of the sender |
| | Query, end, wait for or reap a program | The process that started it. To anybody else the program looks unknown | |
| | Operations of the old interface | Nobody. They named a program by a number that any client could send | |
| `servicemgr` | Everything but health | Who can receive from the endpoint that `servicemgr` reports its start to, which is the launcher | Its own capability to that endpoint |
| | Report health | The process that runs the service, in this boot and with the incarnation that the record has | The process object ID that the launcher gave |

The checks use the yes/no operation and the identity that the kernel writes in the
envelope. None of them keeps an answer for later. A capability that arrives with a
request is closed after it, unless a new record holds it.

Two limits remain:

- `namesvc` knows that the sender is a service, but not which one, because the
  envelope has no service ID. A service can take a name that nobody has yet.
- `servicemgr` cannot start or stop programs itself, because nobody gives it a
  capability to `process_manager`. init starts the services.

Changing either one needs an interface that has to be reviewed first.

## Required kernel and service changes

The kernel binds the boot session, the service ID and the incarnation to the
process that it starts, and init hands over that incarnation instead of its own
count of attempts. The current bootstrap capability probe is process-owner-local
and is not a cross-service authority query.

The implementation must define rollback and restart behavior: stale
incarnations must not be accepted, old endpoint capabilities must stop working
after revocation, and failure to close a transferred capability must retain
its slot until a later close succeeds. No service may report `READY` until its
real authority adapter and endpoint transport are installed.

## Ownership boundary

| Work | Proposed owner |
|---|---|
| Kernel capability operation, process-object binding, IPC provenance, startup contract, and required kernel tests | Claude with kernel/UAPI owners |
| Common userspace adapter, service runtime, and CAN manager consumer | Copilot |
| Init/servicemgr launch composition and cross-architecture native integration | Antigravity with service owners |
| Existing compact/shared-buffer network transport and any reusable data-plane mechanism | Freebuff 1 |
| Approval of permanent interfaces | Architecture review group |

This is a proposed coordination boundary, not an assignment of permission to
change another contributor's shared interfaces.

## Consequences

- The yes/no operation has its number and request. This ADR approves no other
  operation number, syscall, capability right, envelope layout, startup layout, or
  generic shared-memory transport; the changes that need one bring it to review.
- Each kind of resource needs its own kernel operation and negative tests. A
  missing operation means denial.
- Services receive a capability with every request, so slots are reused often. A
  handle comes back after its slot was used 65,535 times. A service must drop a
  handle that it closed or that fails a check, and not keep it for later. An old
  handle can only name another capability of the same service, never one of
  another program.
- Native CAN registration, controller binding, authenticated frame exchange, and
  unauthorized-client rejection remain unqualified.
- Host mocks may validate denial and service policy, but cannot establish
  native IPC or production capability correctness.
- There is no hard-real-time, hardware, or automotive-safety qualification in
  this decision.

## References

- `docs/reviews/BH-SVC-AUTH-001A.md`
- `docs/reviews/BH-AUTO-002B-NATIVE-CAN-BACKEND.md`
- `docs/reviews/BH-NET-RUNTIME-001A.md`
- `interface/include/bharat/uapi/ipc/envelope.h`
- `interface/include/bharat/uapi/init/bootstrap.h`
