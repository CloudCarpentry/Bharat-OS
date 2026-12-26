#include <stdint.h>
#include <stddef.h>
#include <bharat/runtime/freestanding_string.h>
#include "fs/vfs.h"
#include "fs/mount.h"

// Migrate logic from kernel/src/fs/mount.c

#define VFS_MAX_MOUNTS 16

static vfs_mount_t g_mounts[VFS_MAX_MOUNTS];
static size_t g_mount_count = 0;
static uint32_t g_mount_lock = 0;

int vfs_mount_fs(const char* target_path, vfs_node_t* fs_root, capability_t* caller_cap) {
    if (!target_path || !fs_root || !caller_cap) {
        return -1; // Invalid Arg
    }

    if (caller_cap->target_object_id != VFS_NAMESPACE_OBJECT_ID && caller_cap->capability_id != 0) {
        return -2; // Cap Denied
    }
    if ((caller_cap->rights_mask & 2) != 2 && caller_cap->capability_id != 0) {
        return -2; // Cap Denied
    }

    if (target_path[0] != '/') {
        return -1; // Invalid Arg
    }

    while (__atomic_test_and_set(&g_mount_lock, __ATOMIC_ACQUIRE)) {
        // Spin
    }

    if (g_mount_count >= VFS_MAX_MOUNTS) {
        __atomic_clear(&g_mount_lock, __ATOMIC_RELEASE);
        return -3; // No Memory
    }

    strncpy(g_mounts[g_mount_count].target_path, target_path, sizeof(g_mounts[g_mount_count].target_path) - 1);
    g_mounts[g_mount_count].target_path[sizeof(g_mounts[g_mount_count].target_path) - 1] = '\0';
    g_mounts[g_mount_count].target_path_len = strlen(g_mounts[g_mount_count].target_path);
    g_mounts[g_mount_count].root_node = fs_root;
    g_mounts[g_mount_count].mount_cap = *caller_cap;
    g_mounts[g_mount_count].origin_id = caller_cap->capability_id; // Simple mapping for now

    // Default production flags if not specified
    if (g_mounts[g_mount_count].mount_flags == 0) {
        g_mounts[g_mount_count].mount_flags = VFS_MOUNT_NOEXEC | VFS_MOUNT_NOSUID;
    }

    if (vfs_path_prefix_match(target_path, "/")) {
        vfs_root = fs_root;
    }

    g_mount_count++;
    __atomic_clear(&g_mount_lock, __ATOMIC_RELEASE);
    return 0; // OK
}

int vfs_mount(const char* target_path, vfs_node_t* fs_root) {
    (void)target_path;
    (void)fs_root;
    /* Legacy no-capability entrypoint denied by default; use vfs_mount_fs(). */
    return -4;
}

vfs_node_t* vfs_resolve_mount_path(const char* path, capability_t* caller_cap) {
    size_t best_len = 0;
    vfs_node_t *best_node = NULL;
    size_t i = 0;

    if (!path || !caller_cap) {
        return NULL;
    }

    while (__atomic_test_and_set(&g_mount_lock, __ATOMIC_ACQUIRE)) {
        // Spin
    }

    for (i = 0; i < g_mount_count; ++i) {
        const char *mount_path = g_mounts[i].target_path;

        if (caller_cap->capability_id != 0) {
            if (caller_cap->target_object_id != VFS_NAMESPACE_OBJECT_ID &&
                caller_cap->target_object_id != g_mounts[i].root_node->object_id) {
                continue;
            }
        }

        if (!vfs_path_prefix_match(path, mount_path)) {
            continue;
        }

        size_t mount_len = g_mounts[i].target_path_len;

        if (mount_len >= best_len) {
            best_len = mount_len;
            best_node = g_mounts[i].root_node;
            if (best_node) {
                best_node->mnt_context = &g_mounts[i];
            }
        }
    }

    __atomic_clear(&g_mount_lock, __ATOMIC_RELEASE);

    if (!best_node && vfs_root) {
        if (caller_cap->capability_id == 0 ||
            caller_cap->target_object_id == VFS_NAMESPACE_OBJECT_ID ||
            caller_cap->target_object_id == vfs_root->object_id) {
            best_node = vfs_root;
            // Root mount context handling could be improved, but for now:
            if (best_node && g_mount_count > 0 && vfs_path_prefix_match(g_mounts[0].target_path, "/")) {
                best_node->mnt_context = &g_mounts[0];
            }
        }
    }

    return best_node;
}

#ifdef TESTING
void vfs_mount_test_reset_state(void) {
    g_mount_count = 0;
    g_mount_lock = 0;
    vfs_root = NULL;
}
#endif
