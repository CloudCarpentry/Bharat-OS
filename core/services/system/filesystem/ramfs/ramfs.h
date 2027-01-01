#ifndef BHARAT_RAMFS_H
#define BHARAT_RAMFS_H

#include "fs/vfs.h"
#include <stdint.h>

/* Initialize the ramfs driver and register it with VFS. */
int ramfs_init(void);

/* Internal helper: attach a fresh ramfs root to an existing mount object. */
int ramfs_mount_root(vfs_mount_t *mnt);

/* Create a new ramfs instance and return its root node. */
vfs_node_t *ramfs_create_instance(void);

/* Resource accounting helpers used by host tests and diagnostics. */
size_t ramfs_node_count(void);
size_t ramfs_allocated_bytes(void);
size_t ramfs_detached_node_count(void);
size_t ramfs_open_ref_count(void);

#ifdef BHARAT_FS_TESTING
/* Host-test hooks for deterministic allocation failure and footprint checks. */
void ramfs_test_fail_alloc_after(int successful_allocs);
uint32_t ramfs_test_live_node_count(void);
uint32_t ramfs_test_live_data_bytes(void);
#endif

#ifdef TESTING
void ramfs_test_reset_state(void);
#endif

#endif /* BHARAT_RAMFS_H */
