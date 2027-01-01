#ifndef BHARAT_RAMFS_H
#define BHARAT_RAMFS_H

#include "fs/vfs.h"
#include <stdint.h>

/* Initialize the ramfs driver and register it with VFS. */
int ramfs_init(void);

/* Internal helper: attach a fresh ramfs root to an existing mount object. */
int ramfs_mount_root(vfs_mount_t *mnt);

#ifdef BHARAT_FS_TESTING
/* Host-test hooks for deterministic allocation failure and footprint checks. */
void ramfs_test_fail_alloc_after(int successful_allocs);
uint32_t ramfs_test_live_node_count(void);
uint32_t ramfs_test_live_data_bytes(void);
#endif

#endif /* BHARAT_RAMFS_H */
