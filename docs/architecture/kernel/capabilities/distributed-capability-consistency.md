---
title: Distributed Capability Consistency
status: Draft
owner: Documentation Working Group
last_updated: 2026-12-25
tags:
  - architecture
  - capability
  - distributed
  - multikernel
  - consistency
see_also:
  - README.md
version: 0.3
---
# Distributed Capability Consistency

### Contract Status
- **Implemented**: sharing and revoking between CPUs, in `core/kernel/src/cap/cap_remote.c`, for memory and endpoint capabilities.
- **Validated**: on ARM64 by the four-CPU boot check behind `SMP_CAP_MASK`, and by `host_test_capability_ownership`. Other architectures refuse to share, because their second CPU has no scheduler tick.
- **Not implemented**: recovery from a crashed CPU, and removal of mappings and DMA access already made through a revoked capability.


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
2. The destination allocates a slot, installs a live entry whose `parent` is that locator, and replies with the locator of the new entry.
3. The source checks that its entry is still live. If it was revoked during the wait, delegation fails, and the revoke removes the new entry.

If no reply arrives in 50 ms, delegation fails with `K_ERR_TIMEOUT`. A reply that arrives later is answered with `DISCARD`, which frees the entry. Its handle was never given to anyone.

`object_ref` must not be an address, so only memory and endpoint capabilities can be shared between CPUs. One chain of shares may cross CPUs at most 16 times.

Links between parent, child and sibling entries never leave a CPU. A child on another CPU is found by its `parent` locator.

## 4. Revocation Protocol

1. The owner raises the epoch of the root and marks the root and everything derived from it on this CPU as `REVOKING`. A lookup of such an entry fails.
2. The owner sends `MARK` to each CPU in `remote_child_cores`. That CPU marks everything derived from the named entry, and replies with the entries that were shared onwards. The owner follows those too, depth first.
3. Only after every CPU has answered does the owner send `FREE`, children before parents, and free its own entries.

A CPU that waits keeps serving requests, so two CPUs may revoke at the same time, including parts of the same tree. All requests may be repeated.

A CSpace that is destroyed revokes its entries that other CPUs hold children of. Its remaining children are handed to the parent of the destroyed entry, so revoking an ancestor still reaches them.

## 5. Failure Handling Semantics

| Failure Scenario | Resolution Behavior |
| :--- | :--- |
| **A CPU does not answer a delegation** | Delegation fails with `K_ERR_TIMEOUT`. A late installation is discarded. |
| **A CPU does not answer a revoke** | The revoke fails with `K_ERR_TIMEOUT` and the root is quarantined. No slot is reused, and the CPU may still hold a live copy. The caller revokes again. |
| **An entry is pinned by an operation in progress** | It can no longer be looked up. The revoke waits 5 ms, then fails with `K_ERR_TIMEOUT` and may be repeated. |
| **A CPU crashes** | Not handled. Revokes that need its answer keep failing, so the objects stay allocated. |

A CPU answers when it reschedules, on its tick outside kernel code, or while it waits for a reply itself. Kernel code that runs longer than 50 ms without yielding makes other CPUs time out.
