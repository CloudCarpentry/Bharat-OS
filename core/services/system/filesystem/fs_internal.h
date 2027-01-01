#ifndef BHARAT_FS_INTERNAL_H
#define BHARAT_FS_INTERNAL_H

#include <stddef.h>
#include <stdint.h>

#include "fs/vfs.h"
#include "fs/file.h"
#include "fs/mount.h"
#include "fs_diag.h"

/*
 * Internal contracts for the filesystem service.
 *
 * These declarations are intentionally kept inside the service source tree.
 * They are not UAPI and do not change the native capability architecture.
 */

/* Stack-allocated descriptor table bounds. Override for small products. */
#ifndef BH_FS_MAX_OPEN_FILES
#define BH_FS_MAX_OPEN_FILES 64u
#endif

#ifndef BH_FS_MAX_FD_CONTEXTS
#define BH_FS_MAX_FD_CONTEXTS 64u
#endif

#if BH_FS_MAX_OPEN_FILES > 64u
#error "BH_FS_MAX_OPEN_FILES must not exceed 64 (6-bit slot encoding)"
#endif

/* File descriptor = (generation << 6) | slot. */
#define BH_FS_FD_SLOT_BITS 6u
#define BH_FS_FD_SLOT_MASK ((1u << BH_FS_FD_SLOT_BITS) - 1u)
#define BH_FS_FD_GEN_MASK  0x01FFFFFFu

/* Path and component bounds match struct vfs_node.name[256]. */
#define BH_FS_MAX_PATH_BYTES 512u
#define BH_FS_MAX_NAME_LEN   255u

/* Stable negative result codes used by the filesystem service. */
#define FS_ERR_INVALID       (-1)
#define FS_ERR_NOT_FOUND     (-2)
#define FS_ERR_DENIED        (-3)
#define FS_ERR_NO_SPACE      (-4)
#define FS_ERR_FAILURE       (-5)
#define FS_ERR_ROFS          (-6)
#define FS_ERR_NAME_TOO_LONG (-7)
#define FS_ERR_TRAVERSAL     (-8)
#define FS_ERR_BUSY          (-16)

/* --- Path helpers (fd_mgr_path_helper.c) --- */
int fs_validate_path_components(const char *path);
int fs_split_parent_leaf(const char *path,
                         char *parent_path, size_t parent_len,
                         char *leaf_name, size_t leaf_len);

/* --- Descriptor manager (fd_mgr.c) --- */
int fsd_openat_file(int dirfd, const char *path, int flags,
                    capability_t *caller_cap, int *out_fd);
int fsd_open_file(const char *path, int flags,
                  capability_t *caller_cap, int *out_fd);
int fsd_read_file(int fd, void *buffer, size_t size, capability_t *caller_cap);
int fsd_write_file(int fd, const void *buffer, size_t size, capability_t *caller_cap);
int fsd_close_file(int fd, capability_t *caller_cap);
int64_t fsd_lseek_file(int fd, int64_t offset, int whence, capability_t *caller_cap);
int fsd_fstat_file(int fd, void *stat_buf, capability_t *caller_cap);

/* Trusted context cleanup. Matches the full capability id and owner identity. */
int fsd_release_context(const capability_t *caller_cap);
int fsd_release_context_by_id(uint32_t capability_id, uint32_t owner_id);

/* Bounded resource inspection and host-test reset. */
uint32_t fsd_active_context_count(void);
uint32_t fsd_open_descriptor_count(void);
size_t fsd_fd_table_memory_bytes(void);
void fsd_test_reset_state(void);
const fs_diag_counters_t *fsd_get_diagnostics(void);
void fsd_diagnostics_reset(void);

/* --- Mount manager (mount_mgr.c) --- */
int vfs_mount_fs_with_flags(const char *target_path, vfs_node_t *fs_root,
                            capability_t *caller_cap, uint32_t mount_flags);
int vfs_unmount_fs(const char *target_path, capability_t *caller_cap);
int vfs_mount_resolve_ex(const char *path, capability_t *caller_cap,
                         vfs_node_t **out_root, const char **out_relative,
                         vfs_mount_t **out_mount);

#ifdef TESTING
void vfs_file_test_reset_state(void);
void vfs_mount_test_reset_state(void);
void vfs_test_reset_state(void);
#endif

#endif /* BHARAT_FS_INTERNAL_H */
