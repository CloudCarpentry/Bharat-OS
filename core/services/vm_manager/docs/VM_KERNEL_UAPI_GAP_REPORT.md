# What `vm_manager` can ask the kernel for

The operations are object operations on `SYSCALL_CAPABILITY_INVOKE`, defined in
`interface/include/bharat/uapi/system/vmm.h` and handled by
`core/kernel/src/mm/vm/vm_cap_dispatch.c` and `vm_process_space.c`. `kernel_adapter.c` in this directory is the only
user-space caller.

| Operation | Capability it is invoked on | State |
|---|---|---|
| `CREATE` | the caller's own process, `RESOURCE_ALLOC` | Works on MMU-Full and MMU-Lite kernels. Returns a `CAP_TYPE_VM_SPACE` capability that cannot be delegated. |
| `DESTROY` | the space, `VMM_MANAGE` | Works. Ends every mapping first, then revokes the capability. A space that is left over ends together with the process that created it. |
| `MAP` | the space, `MEMORY_MAP`, plus a `CAP_TYPE_MEMORY` capability for the memory | Works. The kernel checks length and rights against the memory capability, and ends the mapping when that is revoked. |
| `UNMAP` | the space, `MEMORY_UNMAP` | Works, and waits until no CPU can use the old translation. |
| `PROTECT` | the space, `VMM_MANAGE` | Works, and flushes the old rights from the TLB of every CPU. |
| `QUERY` | the space, `QUERY` | Works. Returns start, length and protection of the region. |
| `PROCESS_MAP` | a process, `MEMORY_MAP`, plus a memory capability with `MEMORY_MAP` and `DELEGATE` | Works. Maps into the space that the process runs in. |
| `PROCESS_UNMAP`, `PROCESS_PROTECT`, `PROCESS_QUERY` | a process, `MEMORY_UNMAP`, `MEMORY_MAP`, `QUERY` | Work, only on what `PROCESS_MAP` made, never on the program's image or stack. |

An MPU kernel answers `UNSUPPORTED` to all of them, because it has no address translation.

## Startup

Before it reports `READY`, the service creates two spaces, checks that they are different
objects, ends them, and checks that an ended space is refused. If this fails it reports
`FAILED` and prints `VM_MANAGER_BLOCKED: KERNEL_VM_SPACES_UNAVAILABLE`.

## A program's own address space

The kernel creates the address space together with the program. A program that wants the
service to manage memory in it lends it: `ATTACH_SPACE_V1` carries the program's own process
capability with only the `MEMORY_MAP`, `MEMORY_UNMAP` and `QUERY` rights. The service can do
nothing to a program that did not ask, and cannot start, stop or replace one with that
capability. This keeps the service out of what every program has to trust, and program
loading does not depend on it.

The kernel changes the space on the CPU that owns it; the thread of the service goes there. The
program's CSpace gets a copy of the memory capability, and the mapping hangs on that copy. So
the mapping ends when the client closes the memory, when it gives the space back, and when it
ends itself. Each mapping uses one of the program's 64 capability slots.

## Client requests

`core/lib/vm` is the client library. A request arrives in the authenticated receive envelope.

- **Who may use a space.** `CREATE` and `ATTACH` carry a capability to the client's own
  process. The kernel confirms that it names the sender of the message (`BH_PROCESS_OP_IS`),
  so a client cannot name somebody else. Only that client may use the space.
- **When a client ends.** The kernel revokes that capability everywhere before the process is
  gone. The service then ends the client's spaces: at the latest after 32 requests or 1000
  idle scheduler ticks.
- **Memory.** The client creates memory with `BH_MEMORY_OP_CREATE` on its own process
  capability and passes the capability with the map request.
- **Limits.** The service holds a limited number of spaces and memory capabilities per client.
- **Clean-up that is not confirmed.** Closing a capability can time out while another CPU is
  busy: then that CPU may still hold a copy. The service keeps such a capability on a list,
  counts it against its limits, and closes it again later (`BH_VM_RELEASE_RETRY`). One that
  can never be closed keeps its place (`BH_VM_RELEASE_FAILED`). A mapping or a space whose end
  the kernel did not confirm keeps its record.

The meaning of `CREATE_SPACE_V1` and of closing a client changed while the interface is
experimental. `contract_v1.h` lists the revisions.

`USER_INIT: VM_CLIENT_OK` in QEMU shows init creating, mapping, protecting, querying, unmapping
and ending spaces as a client, also when it closes the memory first.
`USER_INIT: OWN_SPACE_OK` shows it using memory that is mapped into its own space, and that a
read-only, unmapped or closed mapping is refused as a system call buffer. In the
four-CPU targets the service lives on another CPU than init.

## Programs that end while their space is lent

`USER_INIT: LENT_SPACE_ENDED_OK` shows init starting and ending 40 programs, in turn on every
CPU, each with three regions mapped by the service. In turn they return from `main()`, are ended
while the service maps, protects and unmaps for them, crash by writing to a page that they
made read-only, and are ended while they sleep. Init checks that each reports no error, can
be reaped, gets a new process id, and that the old process capability no longer works. Each
program checks that its memory was cleared. The service could not serve 40 of them if it kept
anything. Afterwards it serves init as before.

The moment of the forced end varies by a few ticks. It is not aimed at one instruction, so this
test does not prove every interleaving.

## Still missing

1. **Demand paging, file mappings and memory shared between programs** through this service.
2. **A program does not run in a space that this service created.** That is a decision, not a
   gap: see "A program's own address space".
3. **More than 64 capabilities for a program.** Each mapping takes one. The limit should
   depend on the device profile, not be raised for all.
4. **An MPU build has no equivalent.** Its programs keep the memory they were started with.
