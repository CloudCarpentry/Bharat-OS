---
title: Distributed Capability Consistency
status: Draft
owner: Documentation Working Group
last_updated: 2027-01-02
tags:
  - architecture
  - capability
  - distributed
  - multikernel
  - consistency
see_also:
  - README.md
version: 0.4
---
# Distributed Capability Consistency

### Contract Status
- **Implemented**: sharing and revoking between CPUs, in `core/kernel/src/cap/cap_remote.c`, for memory and endpoint capabilities.
- **Validated**: on ARM64, x86_64 and RISC-V by the four-CPU boot check behind `SMP_CAP_MASK`, and by `host_test_capability_ownership` and `host_test_cap_copies`. `host_test_cap_stress` compares two million random operations with a model, where CPUs stop answering and entries are in use during a revoke. The `*_smp_fault_headless` targets stop a CPU while capabilities are shared with it, fetched from it and revoked.
- **Mappings**: a revoke also removes the memory mappings and DMA mappings made through the capability, on every architecture. See section 6 for what is covered.
- **Not implemented**: recovery from a crashed CPU.


## 1. The Distributed Multikernel Context

Bharat-OS capabilities are conceptually sound within a single core's CSpace (rights attenuation, derivation trees, revocation). However, in a true multikernel architecture, capabilities are frequently delegated across core boundaries.

A capability is not fully secure if it is locally rigorous but globally provisional. When a capability crosses a core boundary, the system must guarantee:

- **Stale Epoch Rejection:** The remote capability cannot be used after the original object is revoked.
- **Transactional Delegation:** A grant either fully succeeds on the remote core, or is safely rolled back locally.
- **Bounded Inconsistency:** If a core crashes or a capability is revoked during a cross-core transaction, the failure states must be deterministic and closed.

## 2. Canonical Capability Instance Identity

A capability transferred across a core boundary is an "instance" of the original local capability. It must be universally identifiable to prevent replay attacks and allow global revocation.

Every capability instance sent over uRPC MUST include:

```c
typedef struct cap_instance_id {
    uint32_t origin_core;       // The core that authoritative owns the object
    uint64_t object_id;         // The unique ID of the underlying kernel object
    uint32_t slot_gen;          // Generation number of the local CNode slot
    uint32_t rights_digest;     // Hash or bitmask of the granted rights
} cap_instance_id_t;
```

Derivation edges and transaction destinations MUST use the pointer-free locator below;
kernel addresses and capability-table pointers are never valid cross-core identity:

```c
typedef struct bh_cap_locator {
    uint32_t cspace_id;
    uint16_t owner_core;
    uint16_t slot;
    uint32_t generation;
    uint32_t revocation_epoch;
} bh_cap_locator_t;
```

The owner resolves the CSpace ID locally and validates the slot generation and revocation
epoch before acting. Remote capabilities permit sending an owner-validated operation; they
do not permit direct mutation of another core's CSpace.

This ensures that:
- Stale capability slots reused for new objects will have a new `slot_gen`.
- Capabilities granted with reduced rights have a distinct `rights_digest`.
- A remote core attempting to forge an object ID cannot impersonate the `origin_core`.

## 3. Delegation Protocol

Only the CPU that owns a CSpace changes it. All requests travel in the control lane of the kernel message fabric, so requests from one CPU to another arrive in the order they were sent.

1. The owner of the source records the destination CPU in `remote_child_cores` of the source entry, then sends `INSTALL` with the parent's locator, the rights and the object reference.
2. The destination allocates a slot, adding a page to the table if it is full, installs a live entry whose `parent` is that locator, and replies with the locator of the new entry.
3. The source checks that its entry is still live. If it was revoked during the wait, delegation fails, and the revoke removes the new entry.

If no reply arrives in 50 ms, delegation fails with `K_ERR_TIMEOUT`. A reply that arrives later is answered with `DISCARD`, which frees the entry. Its handle was never given to anyone.

`object_ref` must not be an address, so only memory and endpoint capabilities can be shared between CPUs. One chain of shares may cross CPUs at most 16 times.

Links between parent, child and sibling entries never leave a CPU. An entry whose parent is on another CPU is an *arrival*. Its own CPU keeps it in a list by parent (`cap_arrival_add()`), so a revoke finds it without searching the CSpaces.

## 4. Revocation Protocol

1. The owner raises the epoch of the root and marks the root and everything derived from it on this CPU as `REVOKING`. A lookup of such an entry fails.
2. The owner sends `MARK` to each CPU in `remote_child_cores`. That CPU marks everything derived from the named entry, and replies with the entries that were shared onwards. The owner follows those too, depth first.
3. Only after every CPU has answered does the owner send `FREE`, children before parents, and free its own entries. A CPU refuses `FREE` with `K_ERR_AGAIN` if something was shared onwards from there. The owner then lets it list those entries again and frees their children first. Before an entry is freed, the CPU that owns it ends the access that was set up through it (section 6).

A revoke asks nobody if no entry below the revoked one was ever shared with another CPU. A share is recorded in `remote_child_cores` before it is sent and stays recorded if it times out, so this never skips a CPU that may hold a copy.

A CPU that waits keeps serving requests, so two CPUs may revoke at the same time, including parts of the same tree. All requests may be repeated.

A CSpace that is destroyed revokes its entries that other CPUs hold children of. Its remaining children are handed to the parent of the destroyed entry, so revoking an ancestor still reaches them. If a revoke of one of its entries did not finish, nobody could repeat it later, so the end of the CSpace finishes it. Until that succeeds the CSpace stays.

### Capabilities in Messages

A message may carry a capability to a program on another CPU. The entry it becomes is a child of the sender's entry, so both CPUs have a part in it. There are two ways:

1. **Fetch.** The receiving CPU sends `FETCH` with the locator from the message, and waits. The owner checks its entry, records the CPU in `remote_child_cores`, and answers.
2. **Offer.** An endpoint remembers which CPU received from it last. If the sender runs at home, its CPU does the owner's part for that CPU before it sends, and the message carries the result (`bh_cap_transfer_offer()`). The receiving CPU then adds the entry without asking (`bh_cap_transfer_take()`).

An offer may lie in the endpoint for any time, and a `MARK` that is served meanwhile finds no entry. So each CPU counts the shared entries that it ends, in `cap_remote_end_offers()`, before anybody is sent `MARK` for them. Only that CPU writes the count. The offer names the count at the time it was made, and the receiving CPU compares, with interrupts off until the entry is there:

- **The count is the same.** Every revoke that ends the sender's entry is still to ask this CPU, which was recorded when the offer was made. It will find the entry.
- **The count has changed.** The offer may be out of date. The receiving CPU fetches, and the owner decides.

A message that is received on another CPU than expected is fetched too. An offer therefore never gives more than a fetch would, and a CPU that is wrong about it only loses time.

### Working Copies

A program computes on any CPU, but only its home CPU may use its CSpace. A call that runs on another CPU therefore uses a *working copy* of the capability (`core/kernel/src/cap/cap_copies.c`). These are sending and receiving, and the waits and wake-ups of threads, also in memory that programs share:

1. `cap_use_here()` looks for a copy on this CPU. If there is none, it asks the home CPU with `FETCH_COPY`.
2. The home CPU checks the entry, records the other CPU in `remote_child_cores`, and answers with a child that has the same rights. The child lives in a table that belongs to the other CPU's kernel. No program can name it.
3. The other CPU looks up the copy as it would look up any capability, for every call. The numbers of copies repeat as those of handles do, and all programs on a CPU have their copies in the same table. So the lookup also compares the parent that the copy names with the CSpace and the handle that the program used. The number alone would in the end name the copy of another program.

A revoke treats the copy like any other child on another CPU, so **no use can succeed that begins after the revoke has returned**. The same holds when the program ends. It also means that a revoke of a capability that was used on another CPU has to ask that CPU, and fails if it does not answer.

- The copy needs no `CAP_RIGHT_DELEGATE`, because it gives nobody anything. What a program sends to another one is always its own entry, never the copy.
- Every wait may end a copy. Code that waited calls `cap_use_here()` again and looks up again before it acts.
- If there is no copy, for whatever reason, the thread goes home and the home CPU decides.
- A CPU keeps up to 64 copies. A new one takes the place of an older one, but not of one that a thread waits through. If no place is left, the thread goes home.
- Only endpoint, process and memory capabilities have copies, see `cap_may_be_copied()`. A message that carries a capability is received at home, because only the home CPU may add an entry to the CSpace.

## 5. Failure Handling Semantics

| Failure Scenario | Resolution Behavior |
| :--- | :--- |
| **A CPU does not answer a delegation** | Delegation fails with `K_ERR_TIMEOUT`. The sender notes the request and repeats `DISCARD` until the CPU confirms that no entry made by it is left. |
| **A CPU does not answer a revoke** | The revoke fails with `K_ERR_TIMEOUT` and the root is quarantined. No slot is reused, and that CPU may still hold a live copy. Copies on all CPUs that answer stop working at once. The caller revokes again. |
| **An entry is pinned by an operation in progress** | It can no longer be looked up. The revoke waits 5 ms, then fails with `K_ERR_TIMEOUT` and may be repeated. |
| **A mapping cannot be removed, or a CPU does not confirm the TLB invalidation** | The revoke fails and the root is quarantined. The mapping stays on record, and the next attempt continues with it. |
| **A CPU is silent for 5 seconds** | Requests to it fail without waiting. Nothing is taken from it: revokes that need its answer keep failing, so the objects stay allocated. See [When a CPU Does Not Answer](../cpu-failure-handling.md). |

A CPU answers when it reschedules, on its tick outside kernel code, or while it waits for a reply itself. Kernel code that runs longer than 50 ms without yielding makes other CPUs time out.

## 6. Access That Is Already Set Up

A page mapping or a DMA mapping works without looking at the capability again. The kernel therefore records it with the capability it was made through (`core/kernel/include/capability/cap_access.h`), and a revoke reports success only after that access has ended.

1. The code that maps pins the capability with `cap_validate_and_pin()`.
2. It calls `cap_access_begin()` **before** it maps. This fails with `K_ERR_CAP_REVOKED` if a revoke has started.
3. It maps, calls `cap_access_cancel()` if that fails, and unpins the capability.
4. A revoke waits for the pin, then calls the `end` function of each record. That function removes the mapping, invalidates the translation on every CPU, and only then lets the address range or memory be reused.

An explicit unmap goes through `cap_access_end()`, so the record and the mapping always disappear together. An address space ends the access recorded for it before it is destroyed, and so does a CSpace.

| Capability | Access that a revoke ends |
| :--- | :--- |
| `CAP_TYPE_MEMORY` | Pages mapped with the page mapping system call, regions mapped with `BH_VM_OP_MAP` |
| `CAP_TYPE_HMEM` | The CPU mapping |
| `CAP_TYPE_DMA_GRANT` | The device mapping of the DMA buffer |

Limits:

- Without an IOMMU no software can stop a device that keeps using a physical address. The revoke ends the kernel's DMA mapping. The driver must stop the device before it unpins the buffer.
- Revoking a `CAP_TYPE_DMA_DOMAIN` or `CAP_TYPE_VM_SPACE` capability removes the right to change mappings, not the mappings in the domain or address space.
- `bh_dma_grant_*` is a separate object without a capability. `bh_dma_grant_revoke()` returns the error of a failed unmap and stays in `BH_DMA_GRANT_REVOKING`.
- HMEM device mappings are made with a kernel handle, not a capability, and are not recorded.
