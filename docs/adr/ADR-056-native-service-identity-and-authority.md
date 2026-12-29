---
title: Native service identity, capability authority, and endpoint binding
status: Proposed
owner: Kernel and Services Working Group
last_updated: 2026-12-29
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

The result is that service startup, capability authorization, endpoint
discovery, and service restart cannot yet be joined into a complete production
trust chain. The CAN manager is a consumer of this shared gap, not an
appropriate place to invent a CAN-specific authority mechanism.

No permanent interface choice is approved by this proposal. The kernel and
UAPI owners must review and accept a design before implementing a startup
layout, capability operation, provenance field, or permanent operation number.

## Decision

Keep production native service authorization fail-closed until one of the
following designs is accepted and its required runtime path is implemented.
Test capability resolvers and host mocks are not production evidence.

### Design A: Kernel-issued identity and bounded capability description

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

### Design B: Operation-specific kernel checks and authenticated launch binding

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

## Required kernel and service changes

Both designs need the kernel to bind a fresh boot-session identity and service
incarnation to a launched process or endpoint. The current loader writes a
constant boot-session value, while init's handoff counter does not reach the
child's startup record or kernel IPC provenance. The current bootstrap
capability probe is process-owner-local and is not a cross-service authority
query.

The selected design must define rollback and restart behavior: stale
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
| Permanent interface approval and ADR acceptance | Architecture review group |

This is a proposed coordination boundary, not an assignment of permission to
change another contributor's shared interfaces.

## Consequences

- No new syscall, capability right, operation number, envelope layout, startup
  layout, or generic shared-memory transport is approved by this ADR.
- Until an accepted design is implemented, the current permissive service
  resolvers are blockers, not production adapters; native CAN registration,
  controller binding, authenticated frame exchange, and unauthorized-client
  rejection remain unqualified.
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
