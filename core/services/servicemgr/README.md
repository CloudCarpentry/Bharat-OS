# services/servicemgr

## Purpose
Works alongside `namesvc` to provide clean distributed naming. It establishes reliable service-to-service communication mechanisms across nodes/cores.

## Responsibilities
- **Service Registration**: Tracking available service components system-wide.
- **Endpoint Lookup**: Resolving queries to physical or distributed URPC endpoints.
- **Service Migration Visibility**: Updating routing after service migration.
- **Failover Redirection**: Directing requests to healthy nodes if a component crashes.
- **Versioned Interface Discovery**: Discovering APIs with backwards compatibility limits.

## Who may use it
Only the launcher, which is the program that can receive from the endpoint that `servicemgr` reports its start to, may register, start, stop, query or hand over services. It shows its capability to that endpoint with each request, and the kernel compares it. A service may report only its own health. See [ADR-056](../../../docs/adr/ADR-056-native-service-identity-and-authority.md#what-the-services-check).

`servicemgr` has no capability to `process_manager`, so it cannot start or stop programs itself yet.

## Dependencies
- **May depend on:** `lib/runtime`, `lib/ipc`, standard C library headers.
- **Must not depend on:** `subsys/*`, `ui/*`, direct kernel-private headers.

## Immediate TODOs
- Handshake with local `namesvc`.
- Propagate endpoints globally.

## Status
Stub.
