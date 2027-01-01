#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "fs/vfs.h"
#include "fs/mount.h"

#define VFS_MAX_MOUNTS 16

static vfs_mount_t g_mounts[VFS_MAX_MOUNTS];
static size_t g_mount_count = 0;
static uint32_t g_mount_lock = 0;
static uint64_t g_mount_generation_counter = 0;

static int mount_slot_find_inactive(void) {
    for (size_t i = 0; i < VFS_MAX_MOUNTS; ++i) {
        if (!g_mounts[i].active) return (int)i;
    }
    return -1;
}

static int mount_path_duplicate(const char* target_path) {
    for (size_t i = 0; i < VFS_MAX_MOUNTS; ++i) {
        if (g_mounts[i].active && strcmp(g_mounts[i].target_path, target_path) == 0) {
            return 1;
        }
    }
    return 0;
}

static int mount_root_duplicate(const vfs_node_t* fs_root) {
    for (size_t i = 0; i < VFS_MAX_MOUNTS; ++i) {
        if (g_mounts[i].active && g_mounts[i].root_node == fs_root) {
            return 1;
        }
    }
    return 0;
}

static int cap_mount_authorized(vfs_mount_t* mnt, capability_t* caller_cap, int require_mutation) {
    if (!mnt || !caller_cap) return 0;

    /* Legacy privileged namespace authority. */
    if (caller_cap->capability_id == 0) {
        if (require_mutation && (caller_cap->rights_mask & 2u) != 2u &&
            caller_cap->rights_mask != 0u) {
            /* A non-zero rights mask without mount rights is denied. */
            return 0;
        }
        return 1;
    }

    if (caller_cap->target_object_id != VFS_NAMESPACE_OBJECT_ID &&
        (mnt->root_node == NULL ||
         caller_cap->target_object_id != mnt->root_node->object_id)) {
        return 0;
    }

    if (require_mutation && (caller_cap->rights_mask & 2u) != 2u) {
        return 0;
    }

    return 1;
}

int vfs_mount_flags_valid(uint32_t flags) {
    return (flags & ~VFS_MOUNT_VALID_FLAGS) == 0u;
}

int vfs_mount_is_active(const vfs_mount_t* mount) {
    return mount != NULL && mount->active != 0u;
}

uint64_t vfs_mount_generation_of(const vfs_mount_t* mount) {
    if (!mount) return 0u;
    return mount->mount_generation;
}

int vfs_resolve_mount(const char* path, capability_t* caller_cap, vfs_mount_t** out_mount) {
    vfs_node_t* node = vfs_resolve_mount_path(path, caller_cap);
    if (out_mount) {
        *out_mount = (node != NULL) ? node->mnt_context : NULL;
    }
    return (node != NULL) ? 0 : -1;
}

const char* vfs_mount_relative_path(const char* path, const vfs_mount_t* mount) {
    const char* result = path ? path : "";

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

int vfs_mount_fs(const char* target_path, vfs_node_t* fs_root, capability_t* caller_cap) {
    return vfs_mount_fs_ex(target_path, fs_root, caller_cap,
                           VFS_MOUNT_NOEXEC | VFS_MOUNT_NOSUID);
}

int vfs_mount_fs_ex(const char* target_path, vfs_node_t* fs_root, capability_t* caller_cap,
                    uint32_t mount_flags) {
    if (!target_path || !fs_root || !caller_cap) {
        return -1;
    }

    if (target_path[0] != '/') {
        return -1;
    }

    if (strlen(target_path) >= sizeof(g_mounts[0].target_path)) {
        return -1;
    }

    if (!vfs_mount_flags_valid(mount_flags)) {
        return -7;
    }

    if (mount_flags == 0u) {
        mount_flags = VFS_MOUNT_NOEXEC | VFS_MOUNT_NOSUID;
    }

    while (__atomic_test_and_set(&g_mount_lock, __ATOMIC_ACQUIRE)) {
        /* Spin. */
    }

    if (mount_path_duplicate(target_path)) {
        __atomic_clear(&g_mount_lock, __ATOMIC_RELEASE);
        return -8;
    }

    if (mount_root_duplicate(fs_root)) {
        __atomic_clear(&g_mount_lock, __ATOMIC_RELEASE);
        return -9;
    }

    int slot = mount_slot_find_inactive();
    if (slot < 0) {
        __atomic_clear(&g_mount_lock, __ATOMIC_RELEASE);
        return -3;
    }

    /* Authorize before publishing the mount. */
    /* Selected mount does not exist yet; authorize namespace/root rights. */
    if (caller_cap->capability_id != 0u) {
        if (caller_cap->target_object_id != VFS_NAMESPACE_OBJECT_ID &&
            caller_cap->target_object_id != fs_root->object_id) {
            __atomic_clear(&g_mount_lock, __ATOMIC_RELEASE);
            return -2;
        }
        if ((caller_cap->rights_mask & 2u) != 2u) {
            __atomic_clear(&g_mount_lock, __ATOMIC_RELEASE);
            return -2;
        }
    }

    memset(&g_mounts[slot], 0, sizeof(g_mounts[slot]));
    strncpy(g_mounts[slot].target_path, target_path, sizeof(g_mounts[slot].target_path) - 1);
    g_mounts[slot].target_path[sizeof(g_mounts[slot].target_path) - 1] = '\0';
    g_mounts[slot].target_path_len = strlen(g_mounts[slot].target_path);
    g_mounts[slot].root_node = fs_root;
    g_mounts[slot].mount_cap = *caller_cap;
    g_mounts[slot].origin_id = caller_cap->capability_id;
    g_mounts[slot].mount_flags = mount_flags;
    g_mounts[slot].active = 1u;
    g_mounts[slot].mount_generation = ++g_mount_generation_counter;
    g_mounts[slot].refcount = 0u;

    if (vfs_path_prefix_match(target_path, "/") && strcmp(target_path, "/") == 0) {
        vfs_root = fs_root;
        if (vfs_root) {
            vfs_root->mnt_context = &g_mounts[slot];
            vfs_root->mount_generation = g_mounts[slot].mount_generation;
        }
    }

    fs_root->mnt_context = &g_mounts[slot];
    fs_root->mount_generation = g_mounts[slot].mount_generation;

    g_mount_count++;
    __atomic_clear(&g_mount_lock, __ATOMIC_RELEASE);
    return 0;
}

int vfs_mount_ex(const char* target_path, vfs_node_t* fs_root, capability_t* caller_cap,
                 uint32_t mount_flags) {
    return vfs_mount_fs_ex(target_path, fs_root, caller_cap, mount_flags);
}

int vfs_mount_with_flags(const char* target_path, vfs_node_t* fs_root, capability_t* caller_cap,
                         uint32_t mount_flags) {
    return vfs_mount_fs_ex(target_path, fs_root, caller_cap, mount_flags);
}

int vfs_mount_flags(const char* target_path, vfs_node_t* fs_root, capability_t* caller_cap,
                    uint32_t mount_flags) {
    return vfs_mount_fs_ex(target_path, fs_root, caller_cap, mount_flags);
}

int vfs_mount(const char* target_path, vfs_node_t* fs_root) {
    (void)target_path;
    (void)fs_root;
    /* Legacy no-capability entrypoint denied by default; use vfs_mount_fs(). */
    return -4;
}

static vfs_mount_t* find_active_mount_exact(const char* target_path) {
    for (size_t i = 0; i < VFS_MAX_MOUNTS; ++i) {
        if (g_mounts[i].active && strcmp(g_mounts[i].target_path, target_path) == 0) {
            return &g_mounts[i];
        }
    }
    return NULL;
}

int vfs_unmount_fs(const char* target_path, capability_t* caller_cap) {
    if (!target_path || !caller_cap) return -1;
    if (target_path[0] != '/') return -1;

    while (__atomic_test_and_set(&g_mount_lock, __ATOMIC_ACQUIRE)) {
        /* Spin. */
    }

    vfs_mount_t* mount = find_active_mount_exact(target_path);
    if (!mount) {
        __atomic_clear(&g_mount_lock, __ATOMIC_RELEASE);
        return -1;
    }

    if (!cap_mount_authorized(mount, caller_cap, 1)) {
        __atomic_clear(&g_mount_lock, __ATOMIC_RELEASE);
        return -2;
    }

    /* Backend unmount, if provided, must succeed before state changes. */
    if (mount->root_node && mount->root_node->ops && mount->root_node->ops->unmount) {
        int rc = mount->root_node->ops->unmount(mount);
        if (rc != 0) {
            __atomic_clear(&g_mount_lock, __ATOMIC_RELEASE);
            return -6;
        }
    }

    /* Reject while references remain.  fd_mgr performs the detailed scan; here we\n       only avoid clearing if an obvious root reference exists. */
    if (mount->refcount != 0u) {
        __atomic_clear(&g_mount_lock, __ATOMIC_RELEASE);
        return -5;
    }

    mount->active = 0u;
    mount->root_node = NULL;
    mount->target_path[0] = '\0';
    mount->target_path_len = 0u;

    if (strcmp(target_path, "/") == 0) {
        vfs_root = NULL;
    }

    if (g_mount_count > 0) {
        g_mount_count--;
    }

    __atomic_clear(&g_mount_lock, __ATOMIC_RELEASE);
    return 0;
}

int vfs_unmount(const char* target_path, capability_t* caller_cap) {
    return vfs_unmount_fs(target_path, caller_cap);
}

int vfs_umount_fs(const char* target_path, capability_t* caller_cap) {
    return vfs_unmount_fs(target_path, caller_cap);
}

int vfs_umount(const char* target_path, capability_t* caller_cap) {
    return vfs_unmount_fs(target_path, caller_cap);
}

vfs_node_t* vfs_resolve_mount_path(const char* path, capability_t* caller_cap) {
    size_t best_len = 0;
    vfs_mount_t* best_mount = NULL;
    size_t i = 0;

    if (!path || !caller_cap) {
        return NULL;
    }

    while (__atomic_test_and_set(&g_mount_lock, __ATOMIC_ACQUIRE)) {
        /* Spin. */
    }

    /* Select the longest matching mount before applying authorization. */
    for (i = 0; i < VFS_MAX_MOUNTS; ++i) {
        if (!g_mounts[i].active) continue;
        if (!vfs_path_prefix_match(path, g_mounts[i].target_path)) continue;

        size_t mount_len = g_mounts[i].target_path_len;
        if (mount_len > best_len) {
            best_len = mount_len;
            best_mount = &g_mounts[i];
        }
    }

    __atomic_clear(&g_mount_lock, __ATOMIC_RELEASE);

    if (best_mount != NULL) {
        if (!cap_mount_authorized(best_mount, caller_cap, 0)) {
            return NULL;
        }
        if (best_mount->root_node) {
            best_mount->root_node->mnt_context = best_mount;
            best_mount->root_node->mount_generation = best_mount->mount_generation;
        }
        return best_mount->root_node;
    }

    /* Only an explicitly authorized global root may be used as a fallback. */
    if (vfs_root != NULL) {
        if (caller_cap->capability_id == 0u ||
            caller_cap->target_object_id == VFS_NAMESPACE_OBJECT_ID ||
            caller_cap->target_object_id == vfs_root->object_id) {
            return vfs_root;
        }
    }

    return NULL;
}

size_t vfs_mount_active_count(void) {
    while (__atomic_test_and_set(&g_mount_lock, __ATOMIC_ACQUIRE)) {
        /* Spin. */
    }
    size_t count = g_mount_count;
    __atomic_clear(&g_mount_lock, __ATOMIC_RELEASE);
    return count;
}

#ifdef TESTING
void vfs_mount_test_reset_state(void) {
    g_mount_count = 0;
    g_mount_lock = 0;
    g_mount_generation_counter = 0;
    vfs_root = NULL;
    memset(g_mounts, 0, sizeof(g_mounts));
}
#endif
