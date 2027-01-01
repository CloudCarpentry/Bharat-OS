---
name: bharat-os-capability-security
description: Apply when working on capabilities, CSpace, IPC authorization, rights verification, revocation, generation checks, or security trust boundaries.
---

# Bharat-OS Capability Security Skill

## Foundational Principle

Bharat-OS is an object-capability operating system. Possession of an unforgeable capability token is the sole authority for invoking any operation or accessing any resource.

- **Deny by default**: An operation lacking explicit authority is rejected.
- **Fail closed**: Any unexpected condition, invalid handle, or capability check failure results in immediate access denial (`BH_STATUS_ERR_PERMISSION_DENIED` or `BH_STATUS_ERR_INVALID_CAPABILITY`).

## Capability Verification Model

Every invocation of a capability must validate five dimensions:

1. **Object Type**: The capability references an object matching the requested operation (e.g., `BH_CAP_TYPE_THREAD`, `BH_CAP_TYPE_ASPACE`, `BH_CAP_TYPE_IPC_ENDPOINT`).
2. **Rights Mask**: The capability contains the necessary permission bits for the requested action (e.g., `BH_CAP_RIGHT_READ`, `BH_CAP_RIGHT_WRITE`, `BH_CAP_RIGHT_GRANT`, `BH_CAP_RIGHT_MAP`).
3. **Scope & Namespace**: The capability is valid within the calling process's CSpace (Capability Space).
4. **Liveness & Generation**: The capability's generation counter matches the target object's current generation. If the object was deleted and recreated (ABA situation), the generation check fails.
5. **Ownership & Revocation**: The capability has not been marked revoked in the CSpace revocation tree.

## Security Boundaries & Rules

1. **Usercopy Boundary Before Capability Validation (TOCTOU Prevention)**:
   - When a syscall receives userland memory containing capability handles or descriptor tables, **never validate capabilities while they remain in user memory**.
   - Copy the structure into trusted kernel memory first via `bh_usercopy_from_user()`, then validate and look up capabilities in the kernel copy.
2. **No Capability Bypasses**:
   - Never allow hardcoded "superuser", "root", or synthetic bypass IDs to circumvent capability checks.
   - IPC endpoints, devmgr, vm_manager, and process_manager must authorize every incoming request against the caller's badge / capability.
3. **Revocation Semantics**:
   - Support both single capability invalidation and recursive subtree revocation.
   - Revocation must be atomic with respect to capability lookups.
   - After revocation completes, any subsequent operation using that handle must fail closed.
   - Only the CPU that owns a CSpace shares, revokes or destroys through it; other callers get `K_ERR_CAP_OWNERSHIP`. Reach another CPU's CSpace through `cap_remote.c`, never through its table pointer.
   - Parent, child and sibling links stay on one CPU. A share to another CPU is recorded in `remote_child_cores` before the request is sent. An entry whose parent is on another CPU must be in that CPU's arrival lists: call `cap_arrival_remove()` before its parent changes or it is freed, and `cap_arrival_add()` after the parent is set. A revoke misses an entry that is in neither list.
   - A table grows by a page when it is full. Reach entries through `cap_table_entry()` and `cap_table_slots()`, never `entries[i]`. Code that fills a slot calls `cap_table_make_room()` first, on the owner CPU and with no lock held, because it allocates memory. The page is charged to the process, and the limit on slots stays.
   - Put a child into the list of its siblings with `cap_tree_link()` and take it out with `cap_tree_unlink()`. Setting `first_child` or `next_sibling` by hand breaks the links back.
   - `K_ERR_TIMEOUT` from a revoke means a CPU may still hold the capability. Do not free or reuse the object; revoke again. `cap_table_destroy()` and `aspace_destroy()` can fail the same way, and keep what is left. Do not ignore their result.
   - A type may be shared between CPUs (`cap_type_can_cross_cores()`) only if its `object_ref` is not an address, or if every use checks that `owner_core` is the current CPU. A process capability is of the second kind: `cap_lookup_process()` refuses it on another CPU.
   - The receiver of a message takes a capability with `bh_cap_transfer_install()`, which asks the sender's CPU when that is another one. Shares and revokes can return `K_ERR_TIMEOUT` when a CPU is busy; repeat them. A share that returned `K_ERR_TIMEOUT` is taken back by the kernel, so repeating it makes no second copy.
   - What a program shared with a program on another CPU ends together with the sharer.
   - To give a copy of a program what its original has, use `cap_table_inherit()` for each capability. The new one comes from the lender, so the lender can take it back and the original does not need the right to pass it on. Never copy a table (ADR-051, ADR-052).
   - A name or a path is no authority. What a program may start is an executable image that it has a capability to (`CAP_TYPE_EXECUTABLE`). Do not add a lookup of boot programs by name for programs without the bootstrap authority.
   - A system call that runs away from the program's home CPU uses a working copy: `cap_use_here()`, then the ordinary lookup, on what it returned. Do both again after every wait, and make the check of the object you act on the last one. Never look up in the program's CSpace from another CPU, and never hand out the id of a copy. See "Working Copies" in `docs/architecture/kernel/capabilities/distributed-capability-consistency.md`.
   - A process capability with only `MEMORY_MAP`, `MEMORY_UNMAP` and `QUERY` lends the address space and nothing else. New rights on a process capability must be checked one by one; `PROCESS_MANAGE` does not imply them.
   - Access that outlives the check, such as a page or DMA mapping, must be recorded so that a revoke ends it: `cap_validate_and_pin()`, `cap_access_begin()`, map, `cap_unpin()`. Never map from a copied `object_ref` after a plain lookup. Unmap with `cap_access_end()`. See `core/kernel/include/capability/cap_access.h`.
   - To let one program use memory and end only its access later, derive a capability for it (`BH_MEMORY_OP_DERIVE`), send that one, and close it. Restrictions kept in the entry's `flags`, such as read-only, must be inherited by every copy, on every CPU.
4. **IPC Authorization Coverage**:
   - Every IPC dispatch handler in the microkernel and services must explicitly enforce capability permissions for each sub-operation.
   - Automated linters check that every IPC dispatch route contains an explicit authorization check.

## Verification Checklist

- [ ] Capability type check implemented and verified.
- [ ] Rights bitmask check enforced with exact bit constants (`BH_CAP_RIGHT_*`).
- [ ] Generation counter checked against object generation.
- [ ] Usercopy completed before reading embedded capability handles.
- [ ] Negative tests included:
  - Invoking with wrong capability type (must return `ERR_INVALID_CAPABILITY`).
  - Invoking with missing right (must return `ERR_PERMISSION_DENIED`).
  - Invoking with stale generation / revoked capability (must return `ERR_STALE_HANDLE`).
  - Attempting TOCTOU userland pointer mutation during call.
