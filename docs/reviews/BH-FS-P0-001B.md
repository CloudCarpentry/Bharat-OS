# BH-FS-P0-001B — VFS Mount Lifecycle, Namespace Isolation and RAMFS Resource Integrity

## Scope
- `core/services/system/filesystem/mount_mgr.c`
- `core/services/system/filesystem/fd_mgr.c`
- `core/services/system/filesystem/vfs_stub.c`
- `core/services/system/filesystem/ramfs/ramfs.c`
- `core/services/system/filesystem/ramfs/ramfs.h`
- `quality/tests/host/test_filesystem_isolation.c`

## Invariants
- Mount slots are reused only after the previous mount is inactive and has no open references.
- Slot reuse changes `mount_generation`, so stale node references are rejected.
- The longest matching mount is selected before authorization; unauthorized mounts do not fall back.
- Relative `AT_FDCWD` paths are preserved and resolved against the mount root.
- RAMFS tracks node count, allocated file-buffer bytes and detached nodes.
- Driver registration rejects duplicate names and exhaustion.

## Host verification
- `host_test_filesystem_isolation`: PASS
- `host_test_filesystem_service`: PASS
- ASan/UBSan: PASS
- TSan: PASS

## Measurements
- Repeated mount/unmount: 10,000 deterministic operations completed in the host test loop context.
- RAMFS limits: `CONFIG_RAMFS_MAX_NODES` and `CONFIG_RAMFS_MAX_BYTES`, with smaller defaults for RTOS/MPU/MMU-Lite profiles.