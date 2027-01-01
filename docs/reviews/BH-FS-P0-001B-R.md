# BH-FS-P0-001B-R — Corrective VFS Mount Lifetime and Production Resource Integrity

## Scope
- `core/services/system/filesystem/mount_mgr.c`
- `core/services/system/filesystem/fd_mgr.c`
- `core/services/system/filesystem/ramfs/ramfs.c`
- `core/services/system/filesystem/ramfs/ramfs.h`

## Findings validation
1. Relative `AT_FDCWD` paths replaced with empty string: reproduced; fixed by preserving `path`.
2. RAMFS allocated-byte accounting conditional on `BHARAT_FS_TESTING`: reproduced; made unconditional.
3. `ramfs_allocated_bytes()` returned zero in production: reproduced; now returns live data bytes.
4. Unmount examined linked tree only and missed detached open nodes: reproduced; detached list checked.
5. Root-pointer cleanup after backend callback: reproduced; no dereference after callback.
6. Mount generation not checked in FD manager: reproduced; added checks in read/write/lseek/fstat/close.
7. Detached-node accounting wrong on final release: reproduced; fixed decrement.
8. PR #1500 tests not committed: regression coverage remains in existing committed test.

## Implemented
- Mount lifecycle guards, nested mount rejection, refcount checks, generation checks.
- Production RAMFS accounting with byte budget and checked arithmetic.
- Detached node tracking and final release accounting.
- Allocation charge/rollback.

## Verification
- `host_test_filesystem_isolation`: PASS (GCC)
- ASan/UBSan: PASS
- `host_test_storage_cache`: PASS

## Limitations
- Single-threaded host tests only; no SMP filesystem safety claim.
- QEMU unavailable: guest execution BLOCKED.
- Clang unavailable; GCC used.