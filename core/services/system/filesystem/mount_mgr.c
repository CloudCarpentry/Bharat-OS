#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "fs_internal.h"
#include "fs_diag.h"

#define VFS_MAX_MOUNTS 16u

static vfs_mount_t g_mounts[VFS_MAX_MOUNTS];
static uint8_t g_mount_active[VFS_MAX_MOUNTS];
static size_t g_mount_count = 0u;
static uint32_t g_mount_lock = 0u;
static uint64_t g_mount_generation_counter = 0u;

static inline void fs_mount_lock(void) {
    while (__atomic_test_and_set(&g_mount_lock, __ATOMIC_ACQUIRE)) {}
}

static inline void fs_mount_unlock(void) {
    __atomic_clear(&g_mount_lock, __ATOMIC_RELEASE);
}

static int fs_cap_identity_valid(const capability_t *cap) {
    return cap && cap->capability_id != 0u;
}

static int fs_copy_bounded(char *dst, size_t dst_len, const char *src) {
    size_t i = 0u;
    if (!dst || !src || dst_len == 0u) return FS_ERR_INVALID;
    while (src[i] != '\0') {
        if (i + 1u >= dst_len) return FS_ERR_NAME_TOO_LONG;
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
    return 0;
}

static int fs_streq_bounded(const char *a, const char *b) {
    size_t i = 0u;
    if (!a || !b) return 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) return 0;
        i++;
    }
    return a[i] == b[i];
}

int vfs_mount_flags_valid(uint32_t flags) {
    return (flags & ~VFS_MOUNT_VALID_FLAGS) == 0u;
}

int vfs_mount_is_active(const vfs_mount_t *mount) {
    return mount != NULL && mount->active != 0u;
}

uint64_t vfs_mount_generation_of(const vfs_mount_t *mount) {
    if (!mount) return 0u;
    return mount->mount_generation;
}

int vfs_mount_fs_with_flags(const char *target_path, vfs_node_t *fs_root,
                            capability_t *caller_cap, uint32_t mount_flags) {
    if (!target_path || !fs_root || !caller_cap) return FS_ERR_INVALID;
    if (!fs_cap_identity_valid(caller_cap)) {
        fs_diag_ownership_violation();
        return FS_ERR_DENIED;
    }
    if (caller_cap->target_object_id != VFS_NAMESPACE_OBJECT_ID) {
        fs_diag_ownership_violation();
        return FS_ERR_DENIED;
    }
    if ((caller_cap->rights_mask & 2u) != 2u) {
        fs_diag_ownership_violation();
        return FS_ERR_DENIED;
    }
    if (target_path[0] != '/') return FS_ERR_INVALID;

    int rc = fs_validate_path_components(target_path);
    if (rc != 0) {
        fs_diag_invalid_path();
        return rc;
    }
    size_t target_len = 0u;
    while (target_path[target_len] != '\0') {
        if (target_len + 1u >= sizeof(g_mounts[0].target_path)) {
            return FS_ERR_NAME_TOO_LONG;
        }
        target_len++;
    }

    if (mount_flags != 0u && !vfs_mount_flags_valid(mount_flags)) {
        return FS_ERR_INVALID;
    }

    if (mount_flags == 0u) {
        mount_flags = VFS_MOUNT_NOEXEC | VFS_MOUNT_NOSUID;
    }

    fs_mount_lock();

    for (uint32_t i = 0u; i < VFS_MAX_MOUNTS; i++) {
        if (g_mount_active[i] && fs_streq_bounded(g_mounts[i].target_path, target_path)) {
            fs_mount_unlock();
            return FS_ERR_BUSY;
        }
    }
    for (uint32_t i = 0u; i < VFS_MAX_MOUNTS; i++) {
        if (g_mount_active[i] && g_mounts[i].root_node == fs_root) {
            fs_mount_unlock();
            return FS_ERR_BUSY;
        }
    }

    int slot = -1;
    for (uint32_t i = 0u; i < VFS_MAX_MOUNTS; i++) {
        if (!g_mount_active[i]) {
            slot = (int)i;
            break;
        }
    }
    if (slot < 0) {
        fs_mount_unlock();
        fs_diag_resource_exhaustion();
        return FS_ERR_NO_SPACE;
    }

    vfs_mount_t *mnt = &g_mounts[slot];
    rc = fs_copy_bounded(mnt->target_path, sizeof(mnt->target_path), target_path);
    if (rc != 0) {
        fs_mount_unlock();
        return rc;
    }
    mnt->target_path_len = target_len;
    mnt->root_node = fs_root;
    mnt->driver = NULL;
    mnt->mount_cap = *caller_cap;
    mnt->sb = NULL;
    mnt->origin_id = caller_cap->capability_id;
    mnt->mount_time = 0u;
    mnt->next = NULL;
    mnt->mount_flags = mount_flags;
    mnt->active = 1u;
    mnt->mount_generation = ++g_mount_generation_counter;
    mnt->refcount = 0u;

    fs_root->mnt_context = mnt;
    fs_root->mount_generation = mnt->mount_generation;

    if (fs_streq_bounded(target_path, "/")) {
        vfs_root = fs_root;
    }

    g_mount_active[slot] = 1u;
    g_mount_count++;
    fs_mount_unlock();
    return 0;
}

int vfs_mount_fs(const char *target_path, vfs_node_t *fs_root,
                 capability_t *caller_cap) {
    return vfs_mount_fs_with_flags(target_path, fs_root, caller_cap, 0u);
}

int vfs_mount_fs_ex(const char *target_path, vfs_node_t *fs_root,
                    capability_t *caller_cap, uint32_t mount_flags) {
    return vfs_mount_fs_with_flags(target_path, fs_root, caller_cap, mount_flags);
}

int vfs_mount_ex(const char *target_path, vfs_node_t *fs_root,
                 capability_t *caller_cap, uint32_t mount_flags) {
    return vfs_mount_fs_with_flags(target_path, fs_root, caller_cap, mount_flags);
}

int vfs_mount_with_flags(const char *target_path, vfs_node_t *fs_root,
                         capability_t *caller_cap, uint32_t mount_flags) {
    return vfs_mount_fs_with_flags(target_path, fs_root, caller_cap, mount_flags);
}

int vfs_mount_flags(const char *target_path, vfs_node_t *fs_root,
                    capability_t *caller_cap, uint32_t mount_flags) {
    return vfs_mount_fs_with_flags(target_path, fs_root, caller_cap, mount_flags);
}

int vfs_unmount_fs(const char *target_path, capability_t *caller_cap) {
    if (!target_path || !caller_cap) return FS_ERR_INVALID;
    if (!fs_cap_identity_valid(caller_cap)) {
        fs_diag_ownership_violation();
        return FS_ERR_DENIED;
    }
    if (caller_cap->target_object_id != VFS_NAMESPACE_OBJECT_ID) {
        fs_diag_ownership_violation();
        return FS_ERR_DENIED;
    }
    if ((caller_cap->rights_mask & 2u) != 2u) {
        fs_diag_ownership_violation();
        return FS_ERR_DENIED;
    }
    int rc = fs_validate_path_components(target_path);
    if (rc != 0) {
        fs_diag_invalid_path();
        return rc;
    }

    int slot = -1;
    fs_mount_lock();
    for (uint32_t i = 0u; i < VFS_MAX_MOUNTS; i++) {
        if (!g_mount_active[i]) continue;
        if (fs_streq_bounded(g_mounts[i].target_path, target_path)) {
            slot = (int)i;
            break;
        }
    }
    fs_mount_unlock();
    if (slot < 0) return FS_ERR_NOT_FOUND;

    vfs_mount_t *mnt = &g_mounts[slot];
    if (!mnt->root_node) return FS_ERR_FAILURE;

    vfs_node_t *old_root = mnt->root_node;

    /* Reject unmount while references (including detached open files) exist. */
    if (mnt->refcount != 0u) {
        fs_diag_stale_reference();
        return FS_ERR_BUSY;
    }

    /* Reject removal of a mount that still has nested mounts. */
    fs_mount_lock();
    for (uint32_t i = 0u; i < VFS_MAX_MOUNTS; i++) {
        if (i == (uint32_t)slot || !g_mount_active[i]) continue;
        if (g_mounts[i].target_path_len <= mnt->target_path_len) continue;
        if (vfs_path_prefix_match(g_mounts[i].target_path, mnt->target_path)) {
            fs_mount_unlock();
            return FS_ERR_BUSY;
        }
    }
    fs_mount_unlock();

    int unmount_rc = 0;
    if (old_root && old_root->ops && old_root->ops->unmount) {
        unmount_rc = old_root->ops->unmount(mnt);
        if (unmount_rc != 0) return unmount_rc;
    }

    fs_mount_lock();
    if (old_root && vfs_root == old_root) {
        vfs_root = NULL;
    }
    g_mount_active[slot] = 0u;
    mnt->active = 0u;
    mnt->root_node = NULL;
    mnt->target_path[0] = '\0';
    mnt->target_path_len = 0u;
    mnt->mount_cap.capability_id = 0u;
    mnt->mount_cap.target_object_id = 0u;
    mnt->mount_cap.rights_mask = 0u;
    mnt->mount_cap.owner_core_id = 0u;
    if (g_mount_count > 0u) g_mount_count--;
    fs_mount_unlock();
    return 0;
}

int vfs_unmount(const char *target_path, capability_t *caller_cap) {
    return vfs_unmount_fs(target_path, caller_cap);
}

int vfs_umount_fs(const char *target_path, capability_t *caller_cap) {
    return vfs_unmount_fs(target_path, caller_cap);
}

int vfs_umount(const char *target_path, capability_t *caller_cap) {
    return vfs_unmount_fs(target_path, caller_cap);
}

int vfs_mount_resolve_ex(const char *path, capability_t *caller_cap,
                         vfs_node_t **out_root, const char **out_relative,
                         vfs_mount_t **out_mount) {
    if (!path || !caller_cap || !out_root || !out_relative) {
        return FS_ERR_INVALID;
    }
    if (!fs_cap_identity_valid(caller_cap)) {
        fs_diag_ownership_violation();
        return FS_ERR_DENIED;
    }
    int rc = fs_validate_path_components(path);
    if (rc != 0) {
        fs_diag_invalid_path();
        return rc;
    }
    if (path[0] != '/') return FS_ERR_INVALID;

    int best = -1;
    size_t best_len = 0u;

    fs_mount_lock();
    for (uint32_t i = 0u; i < VFS_MAX_MOUNTS; i++) {
        if (!g_mount_active[i]) continue;
        vfs_mount_t *mnt = &g_mounts[i];
        if (!mnt->root_node) continue;
        if (!vfs_path_prefix_match(path, mnt->target_path)) continue;

        size_t mount_len = mnt->target_path_len;
        if (best < 0 || mount_len > best_len) {
            best = (int)i;
            best_len = mount_len;
        }
    }

    if (best >= 0) {
        vfs_mount_t *mnt = &g_mounts[best];
        fs_mount_unlock();
        if (caller_cap->target_object_id != VFS_NAMESPACE_OBJECT_ID &&
            caller_cap->target_object_id != mnt->root_node->object_id) {
            return FS_ERR_NOT_FOUND;
        }
        *out_root = mnt->root_node;
        *out_relative = path + mnt->target_path_len;
        if (*out_relative && **out_relative == '/') {
            (*out_relative)++;
        }
        if (out_mount) *out_mount = mnt;
        if (*out_root) {
            (*out_root)->mnt_context = mnt;
            (*out_root)->mount_generation = mnt->mount_generation;
        }
        return 0;
    }

    if (vfs_root &&
        (caller_cap->target_object_id == VFS_NAMESPACE_OBJECT_ID ||
         caller_cap->target_object_id == vfs_root->object_id)) {
        *out_root = vfs_root;
        *out_relative = (path[0] == '/') ? path + 1 : path;
        if (out_mount) *out_mount = vfs_root->mnt_context;
        fs_mount_unlock();
        return 0;
    }
    fs_mount_unlock();
    return FS_ERR_NOT_FOUND;
}

vfs_node_t *vfs_resolve_mount_path(const char *path, capability_t *caller_cap) {
    vfs_node_t *root = NULL;
    const char *relative = NULL;
    vfs_mount_t *mnt = NULL;
    if (vfs_mount_resolve_ex(path, caller_cap, &root, &relative, &mnt) != 0) {
        return NULL;
    }
    if (root && mnt) root->mnt_context = mnt;
    return root;
}

int vfs_resolve_mount(const char *path, capability_t *caller_cap,
                      vfs_mount_t **out_mount) {
    vfs_node_t *node = vfs_resolve_mount_path(path, caller_cap);
    if (out_mount) {
        *out_mount = (node != NULL) ? node->mnt_context : NULL;
    }
    return (node != NULL) ? 0 : -1;
}

const char *vfs_mount_relative_path(const char *path, const vfs_mount_t *mount) {
    const char *result = path ? path : "";

    if (!path || !mount || !mount->active) {
        return result;
    }

    if (!vfs_path_prefix_match(path, mount->target_path)) {
        return result;
    }

    result = path + mount->target_path_len;
    while (*result == '/') {
        result++;
    }
    if (*result == '\0') {
        result = "";
    }
    return result;
}

size_t vfs_mount_active_count(void) {
    fs_mount_lock();
    size_t count = g_mount_count;
    fs_mount_unlock();
    return count;
}

size_t vfs_open_file_count(void) {
    return (size_t)fsd_open_descriptor_count();
}

size_t vfs_fs_ref_count(void) {
    return (size_t)fsd_open_descriptor_count();
}

#ifdef TESTING
void vfs_mount_test_reset_state(void) {
    fs_mount_lock();
    for (uint32_t i = 0u; i < VFS_MAX_MOUNTS; i++) {
        g_mount_active[i] = 0u;
        g_mounts[i].active = 0u;
        g_mounts[i].root_node = NULL;
        g_mounts[i].target_path[0] = '\0';
        g_mounts[i].target_path_len = 0u;
        g_mounts[i].mount_flags = 0u;
        g_mounts[i].mount_generation = 0u;
        g_mounts[i].refcount = 0u;
    }
    g_mount_count = 0u;
    g_mount_generation_counter = 0u;
    vfs_root = NULL;
    fs_mount_unlock();
}
#endif
