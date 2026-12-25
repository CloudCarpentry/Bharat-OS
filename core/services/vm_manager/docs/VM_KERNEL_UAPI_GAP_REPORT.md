# What `vm_manager` can ask the kernel for

The operations are object operations on `SYSCALL_CAPABILITY_INVOKE`, defined in
`interface/include/bharat/uapi/system/vmm.h` and handled by
`core/kernel/src/mm/vm/vm_cap_dispatch.c`. `kernel_adapter.c` in this directory is the only
user-space caller.

| Operation | Capability it is invoked on | State |
|---|---|---|
| `CREATE` | the caller's own process, `RESOURCE_ALLOC` | Works on MMU-Full and MMU-Lite kernels. Returns a `CAP_TYPE_VM_SPACE` capability that cannot be delegated. |
| `DESTROY` | the space, `VMM_MANAGE` | Works. Ends every mapping first, then revokes the capability. A space that is left over ends together with the process that created it. |
| `MAP` | the space, `MEMORY_MAP`, plus a `CAP_TYPE_MEMORY` capability for the memory | Works. The kernel checks length and rights against the memory capability, and ends the mapping when that is revoked. |
| `UNMAP` | the space, `MEMORY_UNMAP` | Works, and waits until no CPU can use the old translation. |
| `PROTECT` | the space, `VMM_MANAGE` | Works, and flushes the old rights from the TLB of every CPU. |
| `QUERY` | the space, `QUERY` | Works. Returns start, length and protection of the region. |

An MPU kernel answers `UNSUPPORTED` to all of them, because it has no address translation.

## Startup

Before it reports `READY`, the service creates two spaces, checks that they are different
objects, ends them, and checks that an ended space is refused. If this fails it reports
`FAILED` and prints `VM_MANAGER_BLOCKED: KERNEL_VM_SPACES_UNAVAILABLE`.

## Client requests

`core/lib/vm` is the client library. A request arrives in the authenticated receive envelope.

- **Who may use a space.** With its first request a client passes a send capability to an
  endpoint of its own, the lease. The service recognizes the client by that endpoint, and only
  the client that created a space may use it.
- **When a client ends.** The service asks the kernel whether the lease endpoint is still open
  (`BH_ENDPOINT_OP_PROBE`). When it is not, the service ends the client's spaces.
- **Memory.** The client creates memory with `BH_MEMORY_OP_CREATE` on its own process
  capability and passes the capability with the map request.
- **Limits.** The service holds a limited number of spaces and memory capabilities per client.

`USER_INIT: VM_CLIENT_OK` in QEMU shows init creating, mapping, protecting, querying, unmapping
and ending spaces as a client, also when it closes the memory or the lease first. In the
four-CPU targets the service lives on another CPU than init.

## Still missing

1. **A space cannot be given to a process.** `process_manager` still uses the address space
   that the kernel creates together with the process, so no program runs in a space that this
   service made.
2. **A program cannot map memory into its own address space** through this service.
3. **The lease shows which endpoint a client named, not that the client owns it.** A client
   could name a long-lived endpoint of somebody else. Its spaces then live as long as that
   endpoint, within the client's limits.
