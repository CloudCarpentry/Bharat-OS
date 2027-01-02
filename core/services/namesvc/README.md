# services/namesvc

## Purpose
Name service / endpoint registry. Provides discovery, registration, versioning, and endpoint resolution for other services and apps. Makes URPC and endpoint IPC usable at system scale. Works in tandem with `services/servicemgr` for clean distributed naming.

## Dependencies
- **May depend on:** `lib/runtime`, `lib/ipc`, `lib/cap`, standard C library headers.
- **Must not depend on:** other `services/*` (no service-to-service compile-time dependency yet), `subsys/*`, `ui/*`.
- **Must not use:** direct kernel-private headers.

## Operations
Clients use `bharat/namesvc/client.h`.

- **Register** a name and version with a capability to an endpoint. Only programs that were started as a service can do this. A name belongs to one start of a service, for all its versions, until its endpoint is gone.
- **Unregister** a name. Only the start of the service that registered it can do this, with a capability to the same endpoint. To anybody else the name looks unknown.
- **Look up** a name. Everybody can do this and gets a capability that can only send.

The kernel says who the sender is, and whether a capability names the same endpoint as another one. The service asks it each time and keeps no answers. See [ADR-056](../../../docs/adr/ADR-056-native-service-identity-and-authority.md#what-the-services-check).

## Limits
- It does not know which service the sender is, so a service can take a name that nobody has yet.
- The registry has a fixed number of places and is searched from the start to the end.
