# What `vm_manager` can ask the kernel for

The operations are object operations on `SYSCALL_CAPABILITY_INVOKE`, defined in
`interface/include/bharat/uapi/system/vmm.h` and handled by
`core/kernel/src/mm/vm/vm_cap_dispatch.c`. `kernel_adapter.c` in this directory is the only
user-space caller.

| Operation | Capability it is invoked on | State |
|---|---|---|
| `CREATE` | the caller's own process, `RESOURCE_ALLOC` | Works on MMU-Full and MMU-Lite kernels. Returns a `CAP_TYPE_VM_SPACE` capability that cannot be delegated. |
| `DESTROY` | the space, `VMM_MANAGE` | Works. Ends every mapping first, then revokes the capability. A space that is left over ends together with the process that created it. |
| `MAP` | the space, `MEMORY_MAP`, plus a `CAP_TYPE_MEMORY` capability for the memory | Works in the kernel. The service refuses it, see below. |
| `UNMAP` | the space, `MEMORY_UNMAP` | Works, and waits until no CPU can use the old translation. |
| `PROTECT` | the space, `VMM_MANAGE` | Works, and flushes the old rights from the TLB of every CPU. |
| `QUERY` | the space, `QUERY` | Works. Returns start, length and protection of the region. |

An MPU kernel answers `UNSUPPORTED` to all of them, because it has no address translation.

## Startup

Before it reports `READY`, the service creates two spaces, checks that they are different
objects, ends them, and checks that an ended space is refused. If this fails it reports
`FAILED` and prints `VM_MANAGER_BLOCKED: KERNEL_VM_SPACES_UNAVAILABLE`.

## Still missing

1. **Requests are refused.** The V1 message format does not prove who sent a request, so
   `bh_vm_manager_poll_once()` answers every request with `ERR_PERM`. The service has to move
   to the authenticated receive envelope that `process_manager` uses.
2. **No memory capability in the V1 map request.** `bh_vm_map_request_v1_t` has no field for
   one, so the adapter answers `ERR_UNSUPPORTED`. The capability should travel as the
   message's capability transfer.
3. **A space cannot be given to a process.** `process_manager` still uses the address space
   that the kernel creates together with the process.
