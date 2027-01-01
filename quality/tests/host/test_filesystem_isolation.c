#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fs/vfs.h"
#include "fs/mount.h"
#include "fs/file.h"
#include "ramfs/ramfs.h"

extern int fsd_open_file(const char* path, int flags, capability_t* caller_cap, int* out_fd);
extern int fsd_openat_file(int dirfd, const char* path, int flags, capability_t* caller_cap, int* out_fd);
extern int fsd_close_file(int fd, capability_t* caller_cap);

static capability_t ns_cap(void) {
    capability_t cap = {0};
    cap.capability_id = 1u;
    cap.target_object_id = VFS_NAMESPACE_OBJECT_ID;
    cap.rights_mask = 3u;
    return cap;
}

static capability_t file_cap_for(vfs_node_t* node) {
    capability_t cap = {0};
    cap.capability_id = 2u;
    cap.target_object_id = node->object_id;
    cap.rights_mask = 3u;
    return cap;
}

int main(void) {
    vfs_test_reset_state();
    vfs_mount_test_reset_state();
    vfs_file_test_reset_state();
    ramfs_test_reset_state();

    /* Driver registry integrity. */
    assert(ramfs_init() == 0);
    assert(vfs_register_driver(&(vfs_driver_info_t){ .name = "ramfs", .backend_type = VFS_BACKEND_PSEUDO }) == -2);
    assert(vfs_get_driver("ramfs") != NULL);
    assert(vfs_get_driver("no-such-driver") == NULL);

    /* Basic mount lifecycle. */
    vfs_node_t* root = ramfs_create_instance();
    assert(root != NULL);
    capability_t mount_cap = ns_cap();
    assert(vfs_mount_fs("/", root, &mount_cap) == 0);
    assert(vfs_mount_active_count() == 1u);
    assert(vfs_resolve_mount_path("/", &mount_cap) == root);

    /* Duplicate mount path and same root are rejected. */
    vfs_node_t* root2 = ramfs_create_instance();
    assert(root2 != NULL);
    assert(vfs_mount_fs("/", root2, &mount_cap) != 0);
    assert(vfs_mount_fs("/other", root, &mount_cap) != 0);

    /* Create and open a file, then unlink it while it remains open. */
    assert(root->ops->create(root, "file.txt", 0) == 0);
    vfs_node_t* file_node = root->ops->lookup(root, "file.txt");
    assert(file_node != NULL);
    capability_t fc = file_cap_for(file_node);
    int fd = -1;
    assert(fsd_open_file("/file.txt", VFS_OPEN_READ | VFS_OPEN_WRITE, &fc, &fd) == 0);
    assert(fd >= 0);

    /* Unmount is busy while a descriptor is open, even after unlink. */
    assert(root->ops->remove(root, "file.txt") == 0);
    assert(root->ops->lookup(root, "file.txt") == NULL);
    assert(vfs_unmount_fs("/", &mount_cap) == -5);

    /* Close the descriptor, then unmount succeeds. */
    assert(fsd_close_file(fd, &fc) == 0);
    assert(vfs_unmount_fs("/", &mount_cap) == 0);
    assert(vfs_mount_active_count() == 0u);

    /* Repeated unmount fails safely. */
    assert(vfs_unmount_fs("/", &mount_cap) != 0);

    /* Relative AT_FDCWD resolution. */
    vfs_test_reset_state();
    vfs_mount_test_reset_state();
    vfs_file_test_reset_state();
    ramfs_test_reset_state();
    root = ramfs_create_instance();
    assert(root != NULL);
    assert(vfs_mount_fs("/", root, &mount_cap) == 0);
    assert(root->ops->create(root, "rel.txt", 0) == 0);
    vfs_node_t* rel_node = root->ops->lookup(root, "rel.txt");
    assert(rel_node != NULL);
    capability_t rel_cap = file_cap_for(rel_node);
    int rel_fd = -1;
    assert(fsd_openat_file(-100, "rel.txt", VFS_OPEN_READ | VFS_OPEN_WRITE, &rel_cap, &rel_fd) == 0);
    assert(rel_fd >= 0);
    assert(fsd_close_file(rel_fd, &rel_cap) == 0);

    /* Read-only mount rejects writes. */
    vfs_node_t* ro_root = ramfs_create_instance();
    assert(ro_root != NULL);
    assert(ro_root->ops->create(ro_root, "ro.txt", 0) == 0);
    assert(vfs_mount_fs_ex("/ro", ro_root, &mount_cap,
                           VFS_MOUNT_READONLY | VFS_MOUNT_NOEXEC | VFS_MOUNT_NOSUID) == 0);
    vfs_node_t* ro_node = ro_root->ops->lookup(ro_root, "ro.txt");
    assert(ro_node != NULL);
    capability_t ro_file_cap = file_cap_for(ro_node);
    int ro_fd = -1;
    assert(fsd_open_file("/ro/ro.txt", VFS_OPEN_READ | VFS_OPEN_WRITE, &ro_file_cap, &ro_fd) == -6 ||
           fsd_open_file("/ro/ro.txt", VFS_OPEN_READ | VFS_OPEN_WRITE, &ro_file_cap, &ro_fd) == -2);
    assert(fsd_open_file("/ro/ro.txt", VFS_OPEN_READ, &ro_file_cap, &ro_fd) == 0);
    assert(fsd_close_file(ro_fd, &ro_file_cap) == 0);
    assert(vfs_unmount_fs("/ro", &mount_cap) == 0);

    /* Unauthorized nested mount access is denied without fallback. */
    capability_t bad_cap = ns_cap();
    bad_cap.target_object_id = 999999u;
    assert(vfs_resolve_mount_path("/ro", &bad_cap) == NULL);

    /* Invalid mount flags are rejected. */
    vfs_node_t* flag_root = ramfs_create_instance();
    assert(flag_root != NULL);
    assert(vfs_mount_fs_ex("/flags", flag_root, &mount_cap, 0xFFFFFFFFu) == -7);
    assert(vfs_mount_flags_valid(0xFFFFFFFFu) == 0);

    /* RAMFS aggregate budget and allocation rollback. */
    assert(ramfs_allocated_bytes() == 0u);
    ramfs_test_reset_state();
    vfs_node_t* mem_root = ramfs_create_instance();
    assert(mem_root != NULL);
    assert(mem_root->ops->create(mem_root, "big.txt", 0) == 0);
    vfs_node_t* big_node = mem_root->ops->lookup(mem_root, "big.txt");
    assert(big_node != NULL);
    capability_t big_cap = file_cap_for(big_node);
    (void)big_cap;
    /* Direct write through node ops to exercise budget. */
    vfs_file_t direct_file = { .node = big_node, .flags = VFS_OPEN_WRITE, .offset = 0 };
    char* huge = (char*)malloc(5u * 1024u * 1024u);
    assert(huge != NULL);
    memset(huge, 'x', 5u * 1024u * 1024u);
    int huge_rc = big_node->ops->write(&direct_file, 0, huge, 5u * 1024u * 1024u);
    assert(huge_rc < 0);
    free(huge);
    /* A successful small write charges memory. */
    assert(big_node->ops->write(&direct_file, 0, "abc", 3) == 3);
    assert(ramfs_allocated_bytes() >= 3u);

    /* Repeated mount/unmount remains stable. */
    for (int i = 0; i < 10000; i++) {
        vfs_node_t* iter_root = ramfs_create_instance();
        assert(iter_root != NULL);
        assert(vfs_mount_fs("/iter", iter_root, &mount_cap) == 0);
        assert(vfs_unmount_fs("/iter", &mount_cap) == 0);
    }

    vfs_unmount_fs("/", &mount_cap);
    vfs_mount_fs("/mem", mem_root, &mount_cap);
    vfs_unmount_fs("/mem", &mount_cap);
    vfs_mount_fs("/flagroot", flag_root, &mount_cap);
    vfs_unmount_fs("/flagroot", &mount_cap);
    vfs_mount_fs("/root2", root2, &mount_cap);
    vfs_unmount_fs("/root2", &mount_cap);

    assert(vfs_mount_active_count() == 0u);

    printf("ALL test_filesystem_isolation tests PASSED\n");
    return 0;
}