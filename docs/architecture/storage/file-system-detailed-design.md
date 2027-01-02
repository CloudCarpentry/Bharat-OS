---
title: Storage and Filesystem Detailed Design (Current Implementation State)
status: Proposed
owner: Documentation Working Group
last_updated: 2026-04-25
tags:
  - docs
  - architecture
  - storage
see_also:
  - README.md
---
# Storage and Filesystem Detailed Design (Current Implementation State)

## 1. Purpose

This document is **descriptive**: it captures current code reality, including partial implementations and transitional duplication.

It is not a normative boundary spec. Normative rules live in `vfs-and-filesystem-architecture.md`.

---

## 2. Current implementation map

## 2.1 Filesystem service (`core/services/system/filesystem/`)

- `main.c`
  - profile-aware startup path,
  - block geometry lookup (`block_get_info`),
  - policy/profile resolution (`storage_profile_resolve`),
  - cache initialization (`cache_init_with_profile`).
- `fd_mgr.c`
  - open-file table lifecycle,
  - capability-aware checks on open/read/write/close,
  - limited transitional `openat` behavior (fallback-focused subset).
- `mount_mgr.c`, `namespace_mgr.c`, `vfs_stub.c`
  - service-side mount/namespace and VFS helper scaffolding.

## 2.2 Storage stack (`core/stacks/storage/`)

- `block/block.c`
  - normalized request validation/routing,
  - read/write/flush request semantics.
- `cache/cache.c`
  - profile-budgeted cache entries with cache-owned buffer lifecycle,
  - validated read-fill and fail-closed dirty writeback/flush handling,
  - explicit sync/flush path, pin/reference validation and diagnostics
    (see `docs/reviews/BH-STORAGE-P0-002A.md`).
- `profile.c`
  - profile resolver (app profile + device + architecture signals),
  - backend/cache/queue-depth policy shaping.
- `fs/adapter.c`
  - adapter registry and lookup.
- `partition/partition.c`, `volume/volume.c`
  - MBR/GPT partition discovery and bounded block volumes (host-verified).
- `fs/ramfs/ramfs.c`
  - strongest concrete backend path currently in-tree.
- `fs/fat32/fat32.c`
  - read-only FAT32 engine over bounded volumes (BH-FS-P0-004A), host-verified;
    no write path, no mount integration, not wired into the filesystem service.
- `fs/blob/blob_backend.c`
  - compatibility placeholder (not production blob backend).

## 2.3 Kernel FS boundary (`core/kernel/src/fs`, `core/kernel/include/fs`)

- Mixed transitional state remains:
  - `core/kernel/include/fs/*` provides shared contracts/types.
  - `core/kernel/src/fs/*` still contains compatibility-oriented behavior in some units.

## 2.4 Client boundary (`lib/fs`)

- `fs_client` forwards operations toward filesystem service paths and remains a migration boundary for callers.

---

## 3. Hybrid-state reality (explicit)

Current tree remains hybrid by design during migration:

1. Service path already performs meaningful FD operations.
2. Kernel FS transitional path still exists for compatibility continuity.
3. Duplicate/overlapping symbol ownership patterns still exist in some areas.
4. Service API surface is incomplete for a full POSIX-complete route set.

---

## 4. Known gaps and technical debt

1. **Ownership cleanup debt**
   - duplicate transitional ownership patterns still need collapse.
2. **Service request coverage gap**
   - not all operations (`openat/read/write/stat/mkdir/unlink/rename`) are complete end-to-end through service boundary.
3. **Persistent backend maturity gap**
   - RAMFS is currently the strongest concrete backend path.
4. **Blob backend maturity gap**
   - blob backend remains placeholder compatibility surface.
5. **Cutover completeness gap**
   - not all quality/tests/consumers are fully migrated to clean service-owned paths.

---

## 5. Contributor guidance for implementation updates

When code changes storage/filesystem behavior:

- keep this document reality-based (shipped/partial/stubbed only),
- move normative boundary changes to `vfs-and-filesystem-architecture.md`,
- move future plans to `roadmap.md`,
- keep sandbox-policy semantics aligned with `sandbox-policy.md`.
