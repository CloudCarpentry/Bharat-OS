---
title: "BH-FS-P0-001A: Filesystem Descriptor Isolation, VFS Authorization and RAMFS Lifetime Integrity"
status: Implemented
owner: Filesystem Working Group
last_updated: "2027-01-01"
tags:
  - review
  - filesystem
  - vfs
  - ramfs
  - security
see_also:
  - ../architecture/storage/vfs-and-filesystem-architecture.md
  - ../architecture/storage/file-system-detailed-design.md
---

# BH-FS-P0-001A engineering review

Parent issue: #1327. Do not close the parent issue with this change.
Previous related work: #1478 (block cache lifetime and flush integrity).

## Scope

Changed files:

- `core/services/system/filesystem/fs_internal.h`: internal service constants,
  result codes and helper contracts. Not UAPI.
- `core/services/system/filesystem/fs_diag.h`: internal diagnostics counters
  for ownership violations, resource exhaustion, invalid paths, stale
  references, allocation failures and I/O validation failures.
- `core/services/system/filesystem/fd_mgr.c`: full-identity descriptor table
  registry, generation-checked descriptors, authorization before open/create,
  path and I/O validation, context cleanup, bounded resource diagnostics.
- `core/services/system/filesystem/fd_mgr_path_helper.c`: strict path and
  component validation without truncation; safe parent/leaf splitting.
- `core/services/system/filesystem/mount_mgr.c`: validated mount/unmount,
  explicit read-only mount flag support, longest-prefix namespace resolution
  with mount-root capability enforcement, bounded mount table.
- `core/services/system/filesystem/vfs_stub.c`: fix root prefix matching so a
  mount at `/` covers all absolute paths.
- `core/services/system/filesystem/ramfs/ramfs.c` and `ramfs/ramfs.h`: bounded
  node/data limits, node reference counting, safe unlink-while-open and
  deferred destruction, busy unmount, allocation-failure injection hooks for
  host tests, explicit name/path validation.
- `core/services/system/filesystem/main.c`: carry owner identity into the
  capability context and reject capability IDs that do not fit `capability_t`.
- `quality/tests/host/test_filesystem_isolation.c`: new host regression suite.
- `quality/tests/host/CMakeLists.txt`: register the new host test target.

No filesystem format, Linux syscall, kernel capability architecture, scheduler,
timer, HMEM, AI runtime or GUI code was changed. No new public UAPI was added.

## Defects found

1. `fd_mgr.c` indexed the descriptor table with
   `capability_id % 128`. Capability IDs separated by 128 shared one table, so
   one caller could close, read or overwrite another caller's descriptors.
2. Descriptor numbers were bare slot indexes. After close or context reuse the
   same number could refer to a new file, so stale descriptors were accepted.
3. `do_open_node()` skipped capability checks for capability ID 0. `vfs_mkdir()`
   and `vfs_unlink()` performed no capability check at all and could mutate the
   namespace before any authorization.
4. `fsd_openat_file()` creation walked and created paths without rejecting
   overlong components, `..` traversal or empty components. `split_path()`
   silently truncated parent and leaf names.
5. `vfs_resolve_mount_path()` used `vfs_path_prefix_match()`, which did not
   match `/foo` against a root mount `/`, and mount lookup did not expose the
   path remainder inside a non-root mount.
6. RAMFS `remove()` freed a node recursively even while descriptors still
   pointed to it. Subsequent read, write or close used freed memory.
7. RAMFS had no node count, file size or path/name bounds, returned truncated
   directory entries without a full output reset, and `ramfs_write()` used a
   size-check expression that was unsafe on 32-bit `size_t` builds.
8. There was no context cleanup path and no diagnostics for rejected
   ownership, stale references, invalid paths or allocation failures.

## Implementation

### Descriptor ownership (WP1)

- Descriptor tables are keyed by the full `(capability_id, owner_core_id)`
  pair supplied by the trusted service caller. No modulo mapping remains.
- Descriptor values encode `(generation << 6) | slot`. The first use of a slot
  has generation 0 (so fresh descriptors are still 0..63); close and context
  release advance the per-slot generation. Closed descriptors, stale
  descriptors from a released context and descriptors from a reused table slot
  are rejected.
- Slot allocation, initialization and rollback are explicit. Capacity
  exhaustion returns `FS_ERR_NO_SPACE` without corrupting existing entries.
- Repeated close fails closed. `fsd_release_context()` and
  `fsd_release_context_by_id()` close every descriptor in a matching context
  and advance all slot generations.
- `vfs_dup()` and `vfs_pipe()` have no caller identity parameter, so the legacy
  entrypoints now deny by default instead of borrowing table 0.

### Authorization before mutation (WP2)

- Open requests check capability identity, requested rights, target object
  identity (namespace, node, directory-scoped creation, or mount root within
  its own mount), read-only mount state and directory-handle ownership before
  allocating a descriptor or creating a node.
- Creation checks write rights and target directory authority before
  `create()`. Descriptor capacity is checked before creation. If opening a
  newly created node fails, the creation is rolled back.
- `vfs_mkdir()` and `vfs_unlink()` now validate path, capability, rights,
  object identity and read-only mount before calling the backend.
- Zero capability ID and unsupported identity encodings fail closed at the
  native service boundary. `owner_id` is carried into the service capability
  context instead of being discarded.

### RAMFS object lifetime (WP3)

- Every node has a reference count and a linked flag. Creating/linking a node
  holds one tree reference. `open()` takes a reference and `close()` drops it.
- `remove()` rejects non-empty directories. Removing an object with open
  descriptors detaches it from the namespace (`linked = 0`) and defers
  destruction until the last descriptor closes. Namespace lookup fails
  immediately; existing descriptors remain valid and safe.
- `unmount()` rejects mounts with any open node reference (`FS_ERR_BUSY`).
  When all references are tree-only it frees the tree and clears the mount
  root. Mount-manager unmount detaches the mount only after the backend
  accepts cleanup.

### Path, I/O and resource validation (WP4, WP5)

- Paths are validated without normalization or truncation: total path bound,
  255-byte component bound, no empty components (double/trailing slash), no
  `.` or `..` components, no non-directory traversal.
- Directory descriptors must be live and owned by the caller, have read
  access and refer to a directory. `readdir` rejects non-directory nodes.
- `lseek` uses overflow-checked arithmetic for `SEEK_SET`, `SEEK_CUR` and
  `SEEK_END` and rejects negative or overflowing results.
- Read/write reject null buffers with non-zero length and lengths above
  `INT_MAX`; RAMFS rejects sparse writes beyond the 1 MiB default file limit
  and 64-bit offset addition overflow. Sparse gaps are zero-filled.
- RAMFS bounds: default 1024 live nodes, 1 MiB maximum file size. Descriptor
  tables: default 64 contexts x 64 open files, both compile-time overridable
  (`BH_FS_MAX_FD_CONTEXTS`, `BH_FS_MAX_OPEN_FILES`). Mount table: 16 mounts.

## Memory measurements

Measured on host GCC 13.3.0, x86_64, `sizeof(vfs_file_t) = 48`.

| Item | Before | After |
| --- | ---: | ---: |
| Per-caller table | 3,080 bytes (64 x `vfs_file_t` + lock) | 3,856 bytes (64 generation-checked slots + metadata) |
| Table pool | 128 tables = 394,240 bytes | 64 contexts = 246,784 bytes |
| Descriptor registry static footprint | 394,240 bytes | 246,784 bytes (-147,456 bytes, -37.4%) |

The table counts and slot counts are compile-time bounds. Small embedded
products can lower them; no mandatory maximum-size dynamic allocation is made
for descriptor tables. RAMFS allocates node and data storage on demand up to
the explicit bounds above.

## Verification evidence

Host checks run with GCC 13.3.0; CMake is not installed in this environment, so
the CMake target was not configured. QEMU and cross toolchains are not
installed; QEMU execution is BLOCKED.

| Check | Command | Result |
| --- | --- | --- |
| New filesystem isolation host test | direct GCC build of `test_filesystem_isolation.c` + service sources | PASS |
| ASan + UBSan on new test | same build with `-fsanitize=address,undefined -fno-sanitize-recover=undefined` | PASS |
| Existing filesystem service host test | direct GCC build of `test_filesystem_service.c` + `main.c` | PASS |
| Existing RAMFS standalone test | direct GCC build of `ramfs/test_ramfs.c` | PASS |
| Repository verifier | `python3 tools/agents/verify.py --changed-files ...` | PASS |
| Syscall ABI check | `python3 tools/abi/syscall_abi.py --check` | PASS |
| CMake host test configure/build | `cmake` unavailable | BLOCKED |
| QEMU smoke matrix | QEMU/cross toolchains unavailable | BLOCKED |

Observed host test coverage:

- capability IDs 1 and 129 (colliding under the old modulo map) with
  independent descriptor tables and owner separation;
- unauthorized create/mkdir with no namespace side effect;
- unauthorized read/write/close/lseek with wrong identity, owner or target;
- repeated close, stale descriptor after close and after context release,
  context reuse with advanced generations;
- unlink-while-open safe read/write and deferred node/data destruction;
- read-only mount create/write/mkdir/unlink rejection;
- traversal, dot, empty component, trailing slash, 255-byte accepted and
  256-byte rejected components, total path length rejection, directory
  descriptor ownership;
- allocation failure during write growth, node creation and readdir buffer
  allocation, followed by recovery;
- integer overflow and large/null I/O rejection, sparse zero-filled writes;
- 64-slot FD table exhaustion and recovery, 64-context exhaustion and reuse,
  2000 repeated open/close cycles with zero descriptor/leak growth;
- unmount with open references rejected (`FS_ERR_BUSY`), cross-mount
  namespace escape rejected, unmount succeeds after references close;
- IPC boundary owner identity propagation, cross-owner close rejection and
  >32-bit capability ID rejection.

## Remaining limitations

- The service remains a single-threaded trusted component; atomic spin flags
  are retained but the new table lifecycle is not a general multi-threaded
  filesystem lock design.
- Directory-scoped creation capabilities are bound to the creating context
  entry; directory capabilities do not implement full recursive path policy
  evaluation beyond the mount-root and parent-object checks described above.
- RAMFS is still in-memory only. No persistent filesystem, Linux syscall ABI,
  native IPC qualification or hard real-time claim is made.
- QEMU five-target matrix and CMake host suite remain unexecuted in this
  environment. Issue #1356-style storage qualification and issue #1327 remain
  open until those gates run in CI.
