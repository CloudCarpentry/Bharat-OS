#ifndef BHARAT_RAMFS_H
#define BHARAT_RAMFS_H

#include "fs/vfs.h"

// Initialize the ramfs driver and register it with VFS
int ramfs_init(void);

// Create a new ramfs instance and return its root node.
vfs_node_t* ramfs_create_instance(void);

// Resource accounting helpers used by host tests and diagnostics.
size_t ramfs_node_count(void);
size_t ramfs_allocated_bytes(void);
size_t ramfs_detached_node_count(void);

#ifdef TESTING
void ramfs_test_reset_state(void);
#endif

#endif // BHARAT_RAMFS_H