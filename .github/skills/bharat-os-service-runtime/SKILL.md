---
name: bharat-os-service-runtime
description: Apply when implementing, refactoring, or integrating Bharat-OS userland services, service managers, init sequence, bootstrap, or supervisor protocols.
---

# Bharat-OS Service Runtime Skill

## Role of Userland Services

In Bharat-OS's microkernel architecture, policy is strictly relegated to userland system services:
- `vm_manager`: Virtual memory policy, address space allocation, memory reservation, paging policy.
- `process_manager`: Process lifecycle, ELF loading, task spawning, capability space initialization, thread scheduling priorities.
- `servicemgr`: Service registry, dependency graph resolution, service supervision, heartbeat monitoring, restart backoff.
- `devmgr`: Device discovery, driver lifecycle, bus arbitration, interrupt capability delegation.
- `netmgr`: Network interface orchestration, route tables, protocol stack binding.

## Core Service Runtime Invariants

1. **Production Authority Adapters (No Stubs)**:
   - A service must install a real production kernel authority adapter at startup before entering its event loop.
   - For example, `vm_manager` must install the native authority adapter that binds service operations (`create_aspace`, `map`, `unmap`, `protect`) directly to kernel VM mechanisms.
   - Merely providing mock test adapters or returning `BH_STATUS_ERR_UNSUPPORTED` in production runtime violates the architecture.
   - Authorize a client by the authenticated receive envelope, never by a field of the message. `vm_manager` is the example: only the creator of a space may use it, and the client passes a capability to its own process.
   - Tie what a service keeps for a client to the client's process, not to an endpoint that the client names: somebody else may own that endpoint. `BH_PROCESS_OP_IS` confirms that a process capability names the sender in the envelope, and fails once that process has ended. Check it with requests too, not only when the service is idle.
   - Never ignore the result of closing a capability that a client sent. `BH_ERR_TIMEOUT` means that another CPU may still hold a copy: keep it, count it, and close it again later, as `release_cap()` in `vm_manager.c` does.
   - A service that keeps something for programs needs a check in QEMU that ends them: by exit, by a crash, and by force in the middle of a request. `core/services/core/vm_test_client` is the example.
   - An interface that is still experimental may change its meaning only with a new revision in its contract header, with what changed. A stable one needs a new interface version.
   - The kernel creates a program's address space, and only the program itself lends it to `vm_manager` (`bh_vm_space_attach_own()`). Do not make program loading depend on `vm_manager`.
   - Services live on different CPUs. Do not assume that a client or another service shares the CPU, and do not choose a home CPU in the kernel: that is policy of init and `process_manager`.
   - A library that services link needs `bharat_configure_userspace_library()`. Without it the MPU builds, whose programs are position independent, fail to link.
   - Do not define a weak copy of a library function in a service source. The linker then never takes the real one from the static library, and the service fails or spins with no error.
   - Close the reply capability of a request after the answer, and answer once. A client reuses its reply endpoint for the next request to the same service (`core/lib/ipc/README.md`), so nothing else cleans up. `bharat_ipc_answer_and_recv()` does this and waits for the next request in one system call. Prefer it in a loop that serves one request at a time.
2. **Real Capability Endpoints (No Dummy Handles)**:
   - Services must communicate through runtime-created capability endpoints received during bootstrap.
   - Hardcoded dummy endpoints (e.g. placeholder integer handles or zeroed endpoints) are strictly prohibited.
3. **Bootstrap Protocol & Handshake**:
   - Every system service follows the standard bootstrap sequence:
     ```
     Service entry (main.c)
       │
       ▼
     Initialize internal state (service_init())
       │
       ▼
     Install native kernel authority ops (e.g. bh_vm_install_native_kernel_ops())
       │
       ▼
     Connect to bootstrap endpoint (bharat_bootstrap_init())
       │
       ▼
     Register capability endpoint with name server / servicemgr
       │
       ▼
     Emit runtime marker (e.g. VM_MANAGER_READY / PROCESS_MANAGER_READY)
       │
       ▼
     Enter event loop (service_loop())
     ```
4. **Event Loop & Asynchronous Handling**:
   - Service request loops must be event-driven using IPC message queues, epoll-equivalent dispatchers, or bounded poll mechanisms.
   - An idle service must sleep without a time limit. Do not ask periodically whether something has happened: it keeps CPUs awake. To learn that a started program has ended, use `BH_PROCESS_OP_NOTIFY_EXIT`; the receive then returns `BHARAT_IPC_STATUS_NOTIFIED`. A driver learns the same way of an interrupt of its device, with `BH_DEVICE_OP_NOTIFY_INTERRUPT` (ADR-049); it asks again first and reads the device then. Check with `tools/bench/run_linux_compare.py --idle-of`, see `docs/architecture/kernel/scheduler/idle-cpus.md`.
   - Never use busy spin loops in a service. If no requests are pending, yield or block on the IPC endpoint.
5. **Supervisor Integration & Health**:
   - Respond to periodic supervisor heartbeat pings.
   - Signal state transitions cleanly: `STARTING`, `READY`, `DEGRADED`, `SHUTTING_DOWN`.
   - On unrecoverable error, log structured diagnostic output and exit cleanly so `servicemgr` can apply exponential restart backoff.

## Runtime Verification Markers

A service is only considered runtime-verified when its startup emits its canonical console marker under QEMU:
- `PROCESS_MANAGER_READY`
- `VM_MANAGER_READY`
- `NAMESVC_READY`

`servicemgr`, `devmgr` and `netmgr` do not emit a readiness marker yet. Add one with the change that makes them runtime-verified, and until then report their runtime state as `NOT RUN`.
