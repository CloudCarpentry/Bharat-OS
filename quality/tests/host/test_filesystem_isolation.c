#include <assert.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "fs_service.h"
#include "fs_internal.h"
#include "fs_diag.h"
#include "ramfs/ramfs.h"

static capability_t make_cap(uint32_t id, uint32_t owner, uint32_t target,
                             uint32_t rights) {
    capability_t cap = {0};
    cap.capability_id = id;
    cap.owner_core_id = owner;
    cap.target_object_id = target;
    cap.rights_mask = rights;
    return cap;
}

static capability_t ns_cap(uint32_t id, uint32_t owner) {
    return make_cap(id, owner, VFS_NAMESPACE_OBJECT_ID, VFS_OPEN_READ | VFS_OPEN_WRITE);
}

static vfs_mount_t g_root_holder;

static void mount_root(const char *path, uint32_t flags, vfs_mount_t *holder) {
    memset(holder, 0, sizeof(*holder));
    assert(ramfs_mount_root(holder) == 0);
    assert(holder->root_node != NULL);
    capability_t mnt = ns_cap(9001u, 10u);
    assert(vfs_mount_fs_with_flags(path, holder->root_node, &mnt, flags) == 0);
}

static void setup_fs(void) {
    fsd_test_reset_state();
    vfs_mount_test_reset_state();
    ramfs_test_fail_alloc_after(-1);
    fsd_diagnostics_reset();
    vfs_test_reset_state();
    assert(ramfs_init() == 0);
    mount_root("/", 0u, &g_root_holder);
}

static void teardown_fs(void) {
    fsd_test_reset_state();
    capability_t admin = ns_cap(9001u, 10u);
    /* Unmount any sub-mounts first, then the root. */
    (void)vfs_unmount_fs("/mnt", &admin);
    (void)vfs_unmount_fs("/ro", &admin);
    (void)vfs_unmount_fs("/", &admin);
    vfs_mount_test_reset_state();
    assert(ramfs_test_live_node_count() == 0u);
    assert(ramfs_test_live_data_bytes() == 0u);
}

static void test_colliding_capability_ids_are_isolated(void) {
    setup_fs();
    capability_t a = ns_cap(1u, 7u);
    capability_t b = ns_cap(129u, 7u); /* 1 % 128 == 129 % 128 */

    int fa = -1, fb = -1;
    assert(fsd_open_file("/a", VFS_OPEN_CREAT | VFS_OPEN_RDWR, &a, &fa) == 0);
    assert(fsd_open_file("/b", VFS_OPEN_CREAT | VFS_OPEN_RDWR, &b, &fb) == 0);

    /* Independent descriptor tables may both allocate slot 0 first. */
    assert(fa == 0);
    assert(fb == 0);
    assert(fsd_write_file(fa, "AAAA", 4, &a) == 4);
    assert(fsd_write_file(fb, "BBBB", 4, &b) == 4);
    assert(fsd_lseek_file(fa, 0, 0, &a) == 0);
    assert(fsd_lseek_file(fb, 0, 0, &b) == 0);

    char buf[8] = {0};
    assert(fsd_read_file(fa, buf, 4, &a) == 4);
    assert(memcmp(buf, "AAAA", 4) == 0);
    memset(buf, 0, sizeof(buf));
    assert(fsd_read_file(fb, buf, 4, &b) == 4);
    assert(memcmp(buf, "BBBB", 4) == 0);

    /* Closing B's descriptor must not close A's descriptor. */
    assert(fsd_close_file(fb, &b) == 0);
    assert(fsd_lseek_file(fa, 0, 0, &a) == 0);
    memset(buf, 0, sizeof(buf));
    assert(fsd_read_file(fa, buf, 4, &a) == 4);
    assert(memcmp(buf, "AAAA", 4) == 0);

    /* Owner identity also separates tables for the same capability id. */
    capability_t c = ns_cap(1u, 8u);
    int fc = -1;
    assert(fsd_open_file("/c", VFS_OPEN_CREAT | VFS_OPEN_RDWR, &c, &fc) == 0);
    assert(fc == 0);
    assert(fsd_close_file(fa, &c) == 0); /* c's own fd 0; A's table is separate */
    assert(fsd_read_file(fc, buf, 1, &c) < 0); /* stale/closed in C's table */
    memset(buf, 0, sizeof(buf));
    assert(fsd_lseek_file(fa, 0, 0, &a) == 0);
    assert(fsd_read_file(fa, buf, 4, &a) == 4);
    assert(memcmp(buf, "AAAA", 4) == 0);

    assert(fsd_close_file(fa, &a) == 0);
    assert(fsd_release_context(&c) == 0);
    teardown_fs();
}

static void test_unauthorized_creation_has_no_side_effects(void) {
    setup_fs();
    capability_t admin = ns_cap(1u, 1u);
    int dirfd = -1;
    assert(fsd_open_file("/", VFS_OPEN_READ, &admin, &dirfd) == 0);

    int fd = -1;
    capability_t read_only = make_cap(2u, 1u, VFS_NAMESPACE_OBJECT_ID, VFS_OPEN_READ);
    assert(fsd_open_file("/denied1", VFS_OPEN_CREAT | VFS_OPEN_READ,
                         &read_only, &fd) < 0);
    assert(fsd_open_file("/denied1", VFS_OPEN_READ, &admin, &fd) == FS_ERR_NOT_FOUND);

    capability_t wrong_object = make_cap(3u, 1u, 0x12345678u, 3u);
    assert(fsd_open_file("/denied2", VFS_OPEN_CREAT | VFS_OPEN_RDWR,
                         &wrong_object, &fd) < 0);
    assert(fsd_open_file("/denied2", VFS_OPEN_READ, &admin, &fd) == FS_ERR_NOT_FOUND);

    capability_t zero_cap = make_cap(0u, 1u, VFS_NAMESPACE_OBJECT_ID, 3u);
    assert(fsd_open_file("/denied3", VFS_OPEN_CREAT | VFS_OPEN_RDWR,
                         &zero_cap, &fd) < 0);
    assert(fsd_open_file("/denied3", VFS_OPEN_READ, &admin, &fd) == FS_ERR_NOT_FOUND);

    /* Unauthorized mkdir must not create a directory. */
    assert(vfs_mkdir("/denied_dir", 0, &read_only) < 0);
    assert(vfs_mkdir("/denied_dir2", 0, &wrong_object) < 0);
    assert(fsd_openat_file(dirfd, "denied_dir", VFS_OPEN_READ, &admin, &fd) == FS_ERR_NOT_FOUND);
    assert(fsd_openat_file(dirfd, "denied_dir2", VFS_OPEN_READ, &admin, &fd) == FS_ERR_NOT_FOUND);

    /* A rejected re-creation of an existing path must not truncate or remove it. */
    int existing = -1;
    assert(fsd_open_file("/kept", VFS_OPEN_CREAT | VFS_OPEN_RDWR, &admin, &existing) == 0);
    assert(fsd_write_file(existing, "keep", 4, &admin) == 4);
    assert(fsd_close_file(existing, &admin) == 0);
    assert(fsd_open_file("/kept", VFS_OPEN_CREAT | VFS_OPEN_RDWR,
                         &wrong_object, &fd) < 0);
    fd = -1;
    assert(fsd_open_file("/kept", VFS_OPEN_READ, &admin, &fd) == 0);
    char buf[8] = {0};
    assert(fsd_read_file(fd, buf, 4, &admin) == 4);
    assert(memcmp(buf, "keep", 4) == 0);
    assert(fsd_close_file(fd, &admin) == 0);

    assert(fsd_close_file(dirfd, &admin) == 0);
    teardown_fs();
}

static void test_unauthorized_descriptor_operations(void) {
    setup_fs();
    capability_t a = ns_cap(10u, 1u);
    capability_t b = ns_cap(11u, 1u);
    int fa = -1, fb = -1;
    assert(fsd_open_file("/a", VFS_OPEN_CREAT | VFS_OPEN_RDWR, &a, &fa) == 0);
    assert(fsd_open_file("/b", VFS_OPEN_CREAT | VFS_OPEN_RDWR, &b, &fb) == 0);
    assert(fsd_write_file(fa, "secret", 6, &a) == 6);
    assert(fsd_lseek_file(fa, 0, 0, &a) == 0);

    char buf[16] = {0};
    int second = -1;
    assert(fsd_open_file("/a", VFS_OPEN_READ, &a, &second) == 0); /* slot 1 */
    /* B has no slot 1 in its own table. */
    assert(fsd_read_file(second, buf, 4, &b) < 0);
    assert(fsd_write_file(second, "x", 1, &b) < 0);
    assert(fsd_close_file(second, &b) < 0);
    assert(fsd_close_file(fa, &a) == 0);
    assert(fsd_lseek_file(fa, 0, 0, &a) < 0);

    /* Wrong target object with the same identity must be denied. */
    capability_t swapped = make_cap(10u, 1u, 0xDEADBEEFu, 3u);
    assert(fsd_read_file(second, buf, 4, &swapped) < 0);
    assert(fsd_write_file(second, "x", 1, &swapped) < 0);
    assert(fsd_close_file(second, &swapped) < 0);
    assert(fsd_lseek_file(second, 0, 0, &swapped) < 0);

    /* Wrong owner with the same capability id is a different context. */
    capability_t other_owner = make_cap(10u, 2u, VFS_NAMESPACE_OBJECT_ID, 3u);
    assert(fsd_read_file(second, buf, 4, &other_owner) < 0);
    assert(fsd_close_file(second, &other_owner) < 0);

    assert(fsd_read_file(second, buf, 4, &a) == 4);
    assert(memcmp(buf, "secr", 4) == 0);
    assert(fsd_close_file(second, &a) == 0);
    assert(fsd_close_file(fb, &b) == 0);
    teardown_fs();
}

static void test_stale_descriptor_and_context_reuse(void) {
    setup_fs();
    capability_t a = ns_cap(20u, 3u);
    int fd0 = -1;
    assert(fsd_open_file("/stale", VFS_OPEN_CREAT | VFS_OPEN_RDWR, &a, &fd0) == 0);
    assert(fsd_write_file(fd0, "first", 5, &a) == 5);
    assert(fsd_close_file(fd0, &a) == 0);
    assert(fsd_close_file(fd0, &a) < 0); /* repeated close rejected */

    int fd1 = -1;
    assert(fsd_open_file("/stale", VFS_OPEN_RDWR, &a, &fd1) == 0);
    assert(fd1 != fd0);
    char buf[8] = {0};
    assert(fsd_read_file(fd0, buf, 5, &a) < 0); /* stale generation */
    assert(fsd_close_file(fd0, &a) < 0);
    assert(fsd_read_file(fd1, buf, 5, &a) == 5);
    assert(memcmp(buf, "first", 5) == 0);

    /* Release the whole context. All descriptors belonging to it become stale. */
    assert(fsd_release_context(&a) == 0);
    assert(fsd_read_file(fd1, buf, 5, &a) < 0);
    assert(fsd_close_file(fd1, &a) < 0);
    assert(fsd_release_context(&a) == FS_ERR_NOT_FOUND);

    /* A new context reusing the same identity/table slot must not accept the
     * old descriptor number. */
    int fd2 = -1;
    assert(fsd_open_file("/stale", VFS_OPEN_RDWR, &a, &fd2) == 0);
    assert(fd2 != fd1);
    assert(fsd_read_file(fd1, buf, 5, &a) < 0);
    memset(buf, 0, sizeof(buf));
    assert(fsd_read_file(fd2, buf, 5, &a) == 5);
    assert(memcmp(buf, "first", 5) == 0);
    assert(fsd_close_file(fd2, &a) == 0);
    teardown_fs();
}

static void test_open_file_removal_is_lifetime_safe(void) {
    setup_fs();
    capability_t a = ns_cap(30u, 4u);
    int fd = -1;
    assert(fsd_open_file("/victim", VFS_OPEN_CREAT | VFS_OPEN_RDWR, &a, &fd) == 0);
    assert(fsd_write_file(fd, "hello", 5, &a) == 5);
    uint32_t nodes_before = ramfs_test_live_node_count();
    assert(vfs_unlink("/victim", &a) == 0);

    /* Namespace lookup must fail, but the open reference stays valid. */
    int reopen = -1;
    assert(fsd_open_file("/victim", VFS_OPEN_READ, &a, &reopen) == FS_ERR_NOT_FOUND);
    assert(fsd_lseek_file(fd, 0, 0, &a) == 0);
    char buf[16] = {0};
    assert(fsd_read_file(fd, buf, 8, &a) == 5);
    assert(memcmp(buf, "hello", 5) == 0);
    assert(fsd_lseek_file(fd, 5, 0, &a) == 5);
    assert(fsd_write_file(fd, "!", 1, &a) == 1);
    assert(fsd_lseek_file(fd, 0, 0, &a) == 0);
    memset(buf, 0, sizeof(buf));
    assert(fsd_read_file(fd, buf, 8, &a) == 6);
    assert(memcmp(buf, "hello!", 6) == 0);
    assert(ramfs_test_live_node_count() == nodes_before);

    assert(fsd_close_file(fd, &a) == 0);
    assert(ramfs_test_live_node_count() == (uint32_t)(nodes_before - 1u));
    assert(ramfs_test_live_data_bytes() == 0u);
    teardown_fs();
}

static void test_read_only_mount_enforcement(void) {
    setup_fs();
    capability_t admin = ns_cap(1u, 1u);

    /* Prepare an existing file before mounting read-only. */
    vfs_mount_t holder;
    memset(&holder, 0, sizeof(holder));
    assert(ramfs_mount_root(&holder) == 0);
    assert(holder.root_node->ops->create(holder.root_node, "exists", 0) == 0);
    assert(vfs_mount_fs_with_flags("/ro", holder.root_node, &admin,
                                   VFS_MOUNT_READONLY) == 0);

    int fd = -1;
    assert(fsd_open_file("/ro/exists", VFS_OPEN_WRITE, &admin, &fd) == FS_ERR_ROFS);
    assert(fsd_open_file("/ro/newfile", VFS_OPEN_CREAT | VFS_OPEN_RDWR,
                         &admin, &fd) == FS_ERR_ROFS);
    assert(vfs_mkdir("/ro/newdir", 0, &admin) == FS_ERR_ROFS);
    assert(vfs_unlink("/ro/exists", &admin) == FS_ERR_ROFS);
    assert(holder.root_node->ops->lookup(holder.root_node, "newfile") == NULL);
    assert(holder.root_node->ops->lookup(holder.root_node, "newdir") == NULL);

    assert(fsd_open_file("/ro/exists", VFS_OPEN_READ, &admin, &fd) == 0);
    assert(fsd_write_file(fd, "x", 1, &admin) < 0);
    assert(fsd_close_file(fd, &admin) == 0);

    assert(vfs_unmount_fs("/ro", &admin) == 0);
    teardown_fs();
}

static void test_path_validation_and_traversal(void) {
    setup_fs();
    capability_t admin = ns_cap(40u, 5u);

    int fd = -1;
    assert(fsd_open_file("/secret", VFS_OPEN_CREAT | VFS_OPEN_RDWR, &admin, &fd) == 0);
    assert(fsd_close_file(fd, &admin) == 0);

    assert(fsd_open_file("/secret/../secret", VFS_OPEN_READ, &admin, &fd) < 0);
    assert(fsd_open_file("/../secret", VFS_OPEN_READ, &admin, &fd) < 0);
    assert(fsd_open_file("/./secret", VFS_OPEN_READ, &admin, &fd) < 0);
    assert(fsd_open_file("", VFS_OPEN_READ, &admin, &fd) < 0);
    assert(fsd_open_file("/a//b", VFS_OPEN_READ, &admin, &fd) < 0);
    assert(fsd_open_file("/trailing/", VFS_OPEN_CREAT | VFS_OPEN_RDWR,
                         &admin, &fd) < 0);
    assert(fsd_open_file(".", VFS_OPEN_READ, &admin, &fd) < 0);
    assert(fsd_open_file("..", VFS_OPEN_READ, &admin, &fd) < 0);

    /* A rejected creation must not leave a node behind. */
    assert(fsd_open_file("/secret/../bad", VFS_OPEN_CREAT | VFS_OPEN_RDWR,
                         &admin, &fd) < 0);
    assert(fsd_open_file("/bad", VFS_OPEN_READ, &admin, &fd) == FS_ERR_NOT_FOUND);

    char long_name[300];
    memset(long_name, 'a', sizeof(long_name));
    long_name[299] = '\0';
    char path[320];
    path[0] = '/';
    memcpy(path + 1, long_name, 299);
    path[300] = '\0';
    assert(fsd_open_file(path, VFS_OPEN_CREAT | VFS_OPEN_RDWR, &admin, &fd) < 0);
    assert(fsd_open_file("/", VFS_OPEN_READ, &admin, &fd) == 0);
    assert(vfs_readdir(fd, 0, &admin) != NULL); /* only "secret" exists */
    assert(vfs_readdir(fd, 1, &admin) == NULL);
    assert(fsd_close_file(fd, &admin) == 0);

    /* A 255 byte component is the supported maximum. */
    char max_name[256];
    memset(max_name, 'b', 255);
    max_name[255] = '\0';
    char max_path[257];
    max_path[0] = '/';
    memcpy(max_path + 1, max_name, 256);
    assert(fsd_open_file(max_path, VFS_OPEN_CREAT | VFS_OPEN_RDWR,
                         &admin, &fd) == 0);
    assert(fsd_close_file(fd, &admin) == 0);

    /* 256 byte component is rejected and creates no side effect. */
    char too_long[257];
    memset(too_long, 'c', 256);
    too_long[256] = '\0';
    char too_long_path[258];
    too_long_path[0] = '/';
    memcpy(too_long_path + 1, too_long, 257);
    assert(fsd_open_file(too_long_path, VFS_OPEN_CREAT | VFS_OPEN_RDWR,
                         &admin, &fd) < 0);
    assert(vfs_mkdir(too_long_path, 0, &admin) < 0);

    /* Very long total path is rejected without truncation. */
    char huge[1024];
    size_t pos = 0u;
    for (size_t i = 0u; i < 4u; i++) {
        huge[pos++] = '/';
        for (size_t j = 0u; j < 200u; j++) huge[pos++] = 'd';
    }
    huge[pos] = '\0';
    assert(fsd_open_file(huge, VFS_OPEN_READ, &admin, &fd) < 0);

    /* Directory descriptor ownership checks. */
    int dirfd = -1;
    assert(fsd_open_file("/", VFS_OPEN_READ, &admin, &dirfd) == 0);
    assert(vfs_mkdir("/sub", 0, &admin) == 0);
    int subfd = -1;
    assert(fsd_openat_file(dirfd, "sub/inner", VFS_OPEN_CREAT | VFS_OPEN_RDWR,
                           &admin, &subfd) == 0);
    assert(fsd_close_file(subfd, &admin) == 0);
    int subdirfd = -1;
    assert(fsd_openat_file(dirfd, "sub", VFS_OPEN_READ, &admin, &subdirfd) == 0);
    int inner = -1;
    assert(fsd_openat_file(subdirfd, "inner", VFS_OPEN_READ, &admin, &inner) == 0);
    assert(fsd_close_file(inner, &admin) == 0);
    int filefd = -1;
    assert(fsd_openat_file(dirfd, "secret", VFS_OPEN_READ, &admin, &filefd) == 0);
    assert(fsd_openat_file(filefd, "x", VFS_OPEN_CREAT | VFS_OPEN_RDWR,
                           &admin, &inner) < 0); /* file used as directory */
    assert(fsd_close_file(filefd, &admin) == 0);
    assert(fsd_close_file(subdirfd, &admin) == 0);
    assert(fsd_close_file(dirfd, &admin) == 0);
    teardown_fs();
}

static void test_diagnostics_counters(void) {
    setup_fs();
    capability_t admin = ns_cap(45u, 5u);
    capability_t rogue = make_cap(46u, 5u, VFS_NAMESPACE_OBJECT_ID, VFS_OPEN_READ);
    int fd = -1;
    assert(fsd_open_file("/diag", VFS_OPEN_CREAT | VFS_OPEN_RDWR, &admin, &fd) == 0);
    capability_t swapped = make_cap(45u, 5u, 0x33333333u, 3u);
    assert(fsd_read_file(fd, &fd, 1, &swapped) < 0);
    assert(fsd_close_file(fd, &rogue) < 0);
    assert(fsd_open_file("/diag/../x", VFS_OPEN_CREAT | VFS_OPEN_RDWR,
                         &admin, &fd) < 0);
    assert(fsd_read_file(12345, &fd, sizeof(fd), &admin) < 0);
    const fs_diag_counters_t *diag = fsd_get_diagnostics();
    assert(diag->ownership_violations > 0u);
    assert(diag->invalid_paths > 0u);
    assert(diag->stale_references > 0u);
    teardown_fs();
}

static void test_allocation_failure_and_sparse_io(void) {
    setup_fs();
    capability_t admin = ns_cap(50u, 6u);
    int fd = -1;
    assert(fsd_open_file("/alloc", VFS_OPEN_CREAT | VFS_OPEN_RDWR, &admin, &fd) == 0);
    assert(fsd_write_file(fd, "base", 4, &admin) == 4);
    uint32_t data_before = ramfs_test_live_data_bytes();

    assert(fsd_lseek_file(fd, 64, 0, &admin) == 64);
    ramfs_test_fail_alloc_after(0);
    assert(fsd_write_file(fd, "0123456789", 10, &admin) < 0);
    ramfs_test_fail_alloc_after(-1);
    assert(ramfs_test_live_data_bytes() == data_before);
    assert(fsd_lseek_file(fd, 0, 0, &admin) == 0);
    char buf[32] = {0};
    assert(fsd_read_file(fd, buf, 16, &admin) == 4);
    assert(memcmp(buf, "base", 4) == 0);
    assert(fsd_lseek_file(fd, 0, 2, &admin) == 4); /* SEEK_END */

    /* Sparse write zero-fills the gap. */
    assert(fsd_lseek_file(fd, 100, 0, &admin) == 100);
    assert(fsd_write_file(fd, "X", 1, &admin) == 1);
    assert(fsd_lseek_file(fd, 0, 0, &admin) == 0);
    memset(buf, 0, sizeof(buf));
    assert(fsd_read_file(fd, buf, 16, &admin) == 16);
    for (int i = 0; i < 4; i++) assert(buf[i] == "base"[i]);
    for (int i = 4; i < 16; i++) assert(buf[i] == 0);
    assert(fsd_lseek_file(fd, 99, 0, &admin) == 99);
    char tail[4] = {0};
    assert(fsd_read_file(fd, tail, 2, &admin) == 2);
    assert(tail[0] == 0 && tail[1] == 'X');

    /* Allocation failure during node creation leaves no namespace entry. */
    uint32_t nodes_before = ramfs_test_live_node_count();
    int failfd = -1;
    ramfs_test_fail_alloc_after(0);
    assert(fsd_open_file("/alloc_fail", VFS_OPEN_CREAT | VFS_OPEN_RDWR,
                         &admin, &failfd) < 0);
    ramfs_test_fail_alloc_after(-1);
    assert(ramfs_test_live_node_count() == nodes_before);
    assert(fsd_open_file("/alloc_fail", VFS_OPEN_READ, &admin, &failfd) == FS_ERR_NOT_FOUND);
    /* Recovery after allocation fault clears. */
    assert(fsd_open_file("/alloc_fail", VFS_OPEN_CREAT | VFS_OPEN_RDWR,
                         &admin, &failfd) == 0);
    assert(fsd_close_file(failfd, &admin) == 0);

    /* Allocation failure while allocating a readdir buffer. */
    int dirfd = -1;
    assert(fsd_open_file("/", VFS_OPEN_READ, &admin, &dirfd) == 0);
    ramfs_test_fail_alloc_after(0);
    assert(vfs_readdir(dirfd, 0, &admin) == NULL);
    ramfs_test_fail_alloc_after(-1);
    assert(vfs_readdir(dirfd, 0, &admin) != NULL);
    assert(fsd_close_file(dirfd, &admin) == 0);

    /* Integer overflow and large length rejection. */
    assert(fsd_lseek_file(fd, INT64_MAX, 0, &admin) == INT64_MAX);
    assert(fsd_write_file(fd, "Z", 1, &admin) < 0);
    assert(fsd_lseek_file(fd, 1, 1, &admin) < 0); /* INT64_MAX + 1 */
    assert(fsd_lseek_file(fd, -1, 0, &admin) < 0);
    assert(fsd_lseek_file(fd, INT64_MAX, 2, &admin) < 0);
    assert(fsd_write_file(fd, buf, (size_t)-1, &admin) < 0);
    assert(fsd_write_file(fd, NULL, 1, &admin) < 0);
    assert(fsd_read_file(fd, NULL, 1, &admin) < 0);
    assert(fsd_lseek_file(fd, 0, 0, &admin) == 0);
    memset(buf, 0, sizeof(buf));
    assert(fsd_read_file(fd, buf, 4, &admin) == 4);
    assert(memcmp(buf, "base", 4) == 0);

    /* Direct driver overflow guard. */
    vfs_node_t *root = g_root_holder.root_node;
    vfs_node_t *alloc_node = root->ops->lookup(root, "alloc");
    assert(alloc_node != NULL);
    vfs_file_t direct_file = {0};
    direct_file.node = alloc_node;
    assert(alloc_node->ops->write(&direct_file, UINT64_MAX - 4u, "0123456789", 10) == -1);
    assert(alloc_node->ops->write(&direct_file, 0, "0123456789", (size_t)-1) == -1);

    assert(fsd_close_file(fd, &admin) == 0);
    teardown_fs();
}

static void test_fd_exhaustion_and_recovery(void) {
    setup_fs();
    capability_t admin = ns_cap(60u, 7u);
    int init = -1;
    assert(fsd_open_file("/file", VFS_OPEN_CREAT | VFS_OPEN_RDWR, &admin, &init) == 0);
    assert(fsd_close_file(init, &admin) == 0);

    int fds[BH_FS_MAX_OPEN_FILES];
    for (uint32_t i = 0u; i < BH_FS_MAX_OPEN_FILES; i++) {
        fds[i] = -1;
        assert(fsd_open_file("/file", VFS_OPEN_READ, &admin, &fds[i]) == 0);
    }
    assert(fsd_open_descriptor_count() == BH_FS_MAX_OPEN_FILES);
    int overflow_fd = -1;
    assert(fsd_open_file("/file", VFS_OPEN_READ, &admin, &overflow_fd) == FS_ERR_NO_SPACE);

    /* Close one slot and recover it. */
    uint32_t victim = BH_FS_MAX_OPEN_FILES / 2u;
    int old_fd = fds[victim];
    assert(fsd_close_file(old_fd, &admin) == 0);
    int reused = -1;
    assert(fsd_open_file("/file", VFS_OPEN_READ, &admin, &reused) == 0);
    assert(reused != old_fd);
    assert(fsd_read_file(old_fd, &overflow_fd, 1, &admin) < 0);
    assert(fsd_close_file(old_fd, &admin) < 0);

    for (uint32_t i = 0u; i < BH_FS_MAX_OPEN_FILES; i++) {
        if (i == victim) continue;
        assert(fsd_close_file(fds[i], &admin) == 0);
    }
    assert(fsd_close_file(reused, &admin) == 0);
    assert(fsd_open_descriptor_count() == 0u);

    /* Repeated open/close cycles must not leak descriptors or nodes. */
    uint32_t nodes = ramfs_test_live_node_count();
    for (int i = 0; i < 2000; i++) {
        int fd = -1;
        assert(fsd_open_file("/file", VFS_OPEN_READ, &admin, &fd) == 0);
        assert(fsd_close_file(fd, &admin) == 0);
    }
    assert(fsd_open_descriptor_count() == 0u);
    assert(ramfs_test_live_node_count() == nodes);
    teardown_fs();
}

static void test_context_exhaustion(void) {
    setup_fs();
    capability_t admin = ns_cap(70u, 8u);
    int file_fd = -1;
    assert(fsd_open_file("/ctx", VFS_OPEN_CREAT | VFS_OPEN_RDWR, &admin, &file_fd) == 0);
    assert(fsd_close_file(file_fd, &admin) == 0);
    assert(fsd_release_context(&admin) == 0);

    for (uint32_t i = 0u; i < BH_FS_MAX_FD_CONTEXTS; i++) {
        capability_t c = ns_cap(1000u + i, 20u);
        int fd = -1;
        assert(fsd_open_file("/ctx", VFS_OPEN_READ, &c, &fd) == 0);
    }
    assert(fsd_active_context_count() == BH_FS_MAX_FD_CONTEXTS);
    capability_t extra = ns_cap(2000u, 20u);
    int extra_fd = -1;
    assert(fsd_open_file("/ctx", VFS_OPEN_READ, &extra, &extra_fd) == FS_ERR_NO_SPACE);

    capability_t first = ns_cap(1000u, 20u);
    assert(fsd_release_context(&first) == 0);
    assert(fsd_active_context_count() == (BH_FS_MAX_FD_CONTEXTS - 1u));
    assert(fsd_open_file("/ctx", VFS_OPEN_READ, &extra, &extra_fd) == 0);
    assert(fsd_active_context_count() == BH_FS_MAX_FD_CONTEXTS);
    teardown_fs();
}

static void test_unmount_respects_open_references(void) {
    setup_fs();
    capability_t admin = ns_cap(80u, 9u);
    int fd = -1;
    assert(fsd_open_file("/openfile", VFS_OPEN_CREAT | VFS_OPEN_RDWR, &admin, &fd) == 0);
    assert(fsd_write_file(fd, "data", 4, &admin) == 4);

    /* Root mount cannot be unmounted while a descriptor holds a node ref. */
    assert(vfs_unmount_fs("/", &admin) == FS_ERR_BUSY);
    assert(fsd_lseek_file(fd, 0, 0, &admin) == 0);
    char buf[8] = {0};
    assert(fsd_read_file(fd, buf, 4, &admin) == 4);
    assert(memcmp(buf, "data", 4) == 0);

    assert(fsd_close_file(fd, &admin) == 0);
    /* Cross-mount namespace isolation: a mount-root capability cannot escape. */
    vfs_mount_t sub;
    memset(&sub, 0, sizeof(sub));
    assert(ramfs_mount_root(&sub) == 0);
    assert(sub.root_node->ops->create(sub.root_node, "inside", 0) == 0);
    assert(vfs_mount_fs("/mnt", sub.root_node, &admin) == 0);

    capability_t sub_cap = make_cap(81u, 9u, sub.root_node->object_id, 3u);
    int subfd = -1;
    assert(fsd_open_file("/mnt/inside", VFS_OPEN_READ, &sub_cap, &subfd) == 0);
    assert(fsd_close_file(subfd, &sub_cap) == 0);
    int escape = -1;
    assert(fsd_open_file("/openfile", VFS_OPEN_READ, &sub_cap, &escape) == FS_ERR_NOT_FOUND);
    assert(fsd_open_file("/mnt/../openfile", VFS_OPEN_READ, &sub_cap, &escape) < 0);

    assert(vfs_unmount_fs("/mnt", &admin) == 0);

    /* Descriptor opened on the root mount is gone; now unmount succeeds. */
    assert(fsd_release_context(&admin) == 0);
    assert(vfs_unmount_fs("/", &admin) == 0);
    assert(ramfs_test_live_node_count() == 0u);
    vfs_mount_test_reset_state();
}

static void test_service_boundary_identity(void) {
    setup_fs();
    fs_ipc_req_t req;
    fs_ipc_resp_t resp;
    memset(&req, 0, sizeof(req));
    req.opcode = FS_IPC_OP_OPEN;
    req.flags = VFS_OPEN_CREAT | VFS_OPEN_RDWR;
    memcpy(req.path, "/ipc", 5);

    fs_ipc_caller_t caller = {
        .capability_id = 300u,
        .target_object_id = VFS_NAMESPACE_OBJECT_ID,
        .rights_mask = VFS_OPEN_READ | VFS_OPEN_WRITE,
        .owner_id = 77u,
    };
    assert(fs_service_handle_req(&caller, &req, &resp) == 0);
    int fd = resp.fd;
    assert(fd >= 0);

    /* Same capability id in a different owner context is isolated. */
    fs_ipc_caller_t other_owner = caller;
    other_owner.owner_id = 78u;
    fs_ipc_req_t close_req;
    memset(&close_req, 0, sizeof(close_req));
    close_req.opcode = FS_IPC_OP_CLOSE;
    close_req.fd = fd;
    assert(fs_service_handle_req(&other_owner, &close_req, &resp) < 0);

    /* Caller identities outside 32-bit capability_t are rejected. */
    fs_ipc_caller_t too_wide = caller;
    too_wide.capability_id = (uint64_t)UINT32_MAX + 1u;
    assert(fs_service_handle_req(&too_wide, &close_req, &resp) == FS_IPC_ERR_DENIED);
    assert(fs_service_handle_req(&caller, &close_req, &resp) == 0);
    teardown_fs();
}

int main(void) {
    test_colliding_capability_ids_are_isolated();
    test_unauthorized_creation_has_no_side_effects();
    test_unauthorized_descriptor_operations();
    test_stale_descriptor_and_context_reuse();
    test_open_file_removal_is_lifetime_safe();
    test_read_only_mount_enforcement();
    test_path_validation_and_traversal();
    test_diagnostics_counters();
    test_allocation_failure_and_sparse_io();
    test_fd_exhaustion_and_recovery();
    test_context_exhaustion();
    test_unmount_respects_open_references();
    test_service_boundary_identity();
    printf("ALL test_filesystem_isolation tests PASSED\n");
    return 0;
}
