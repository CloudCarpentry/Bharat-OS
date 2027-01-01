#include "fs_internal.h"
#include "fs_diag.h"

#include <limits.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Bounded per-caller descriptor table registry.
 *
 * The previous implementation indexed a fixed process table with
 * (capability_id % MAX_PROCESSES). Different capability identities that share
 * a modulo value therefore shared the same descriptor table and could close
 * or read each other's files.
 *
 * A table is now keyed by the full capability_id and owner identity supplied
 * by the trusted service caller. Descriptors carry a per-slot generation so
 * that closed descriptors and reused contexts cannot alias a new open file.
 */

typedef struct {
    vfs_file_t file;
    uint32_t generation;
    uint32_t auth_object_id;
} fd_slot_t;

typedef struct {
    uint32_t capability_id;
    uint32_t owner_id;
    int active;
    uint32_t lock;
    uint32_t next_generation[BH_FS_MAX_OPEN_FILES];
    fd_slot_t files[BH_FS_MAX_OPEN_FILES];
} fs_fd_table_t;

static fs_fd_table_t g_fd_tables[BH_FS_MAX_FD_CONTEXTS];
static uint32_t g_fd_registry_lock;

static inline void fs_lock(uint32_t *lock) {
    while (__atomic_test_and_set(lock, __ATOMIC_ACQUIRE)) {}
}

static inline void fs_unlock(uint32_t *lock) {
    __atomic_clear(lock, __ATOMIC_RELEASE);
}

static uint32_t fs_gen_next(uint32_t generation) {
    generation = (generation + 1u) & BH_FS_FD_GEN_MASK;
    if (generation == 0u) generation = 1u;
    return generation;
}

static int fs_cap_identity_valid(const capability_t *cap) {
    return cap && cap->capability_id != 0u;
}

static fs_fd_table_t *fs_table_find_locked(const capability_t *cap) {
    for (uint32_t i = 0u; i < BH_FS_MAX_FD_CONTEXTS; i++) {
        fs_fd_table_t *t = &g_fd_tables[i];
        if (t->active &&
            t->capability_id == cap->capability_id &&
            t->owner_id == cap->owner_core_id) {
            return t;
        }
    }
    return NULL;
}

static fs_fd_table_t *fs_table_get(const capability_t *cap, int create) {
    if (!fs_cap_identity_valid(cap)) {
        fs_diag_ownership_violation();
        return NULL;
    }
    fs_lock(&g_fd_registry_lock);
    fs_fd_table_t *t = fs_table_find_locked(cap);
    if (!t && create) {
        for (uint32_t i = 0u; i < BH_FS_MAX_FD_CONTEXTS; i++) {
            if (!g_fd_tables[i].active) {
                t = &g_fd_tables[i];
                t->capability_id = cap->capability_id;
                t->owner_id = cap->owner_core_id;
                t->active = 1;
                /* next_generation[] deliberately is not reset: it records
                 * the lifecycle history of the reused table slot. */
                for (uint32_t s = 0u; s < BH_FS_MAX_OPEN_FILES; s++) {
                    t->files[s].file.in_use = 0;
                    t->files[s].file.node = NULL;
                    t->files[s].file.private_data = NULL;
                    t->files[s].generation = 0u;
                    t->files[s].auth_object_id = 0u;
                }
                break;
            }
        }
        if (!t) fs_diag_resource_exhaustion();
    }
    fs_unlock(&g_fd_registry_lock);
    return t;
}

static int fs_slot_parse(fs_fd_table_t *table, int fd, int *out_slot) {
    if (!table || !out_slot || fd < 0) return FS_ERR_INVALID;
    uint32_t ufd = (uint32_t)fd;
    uint32_t slot = ufd & BH_FS_FD_SLOT_MASK;
    uint32_t gen = ufd >> BH_FS_FD_SLOT_BITS;
    if (slot >= BH_FS_MAX_OPEN_FILES) {
        fs_diag_stale_reference();
        return FS_ERR_NOT_FOUND;
    }
    fd_slot_t *s = &table->files[slot];
    if (!s->file.in_use) {
        fs_diag_stale_reference();
        return FS_ERR_NOT_FOUND;
    }
    if (s->generation != gen) {
        fs_diag_stale_reference();
        return FS_ERR_NOT_FOUND;
    }
    *out_slot = (int)slot;
    return 0;
}

static int fs_table_has_free_slot(const capability_t *cap) {
    fs_fd_table_t *table = fs_table_get(cap, 1);
    if (!table) return 0;
    fs_lock(&table->lock);
    int found = 0;
    for (uint32_t i = 0u; i < BH_FS_MAX_OPEN_FILES; i++) {
        if (!table->files[i].file.in_use) {
            found = 1;
            break;
        }
    }
    fs_unlock(&table->lock);
    if (!found) fs_diag_resource_exhaustion();
    return found;
}

static int fs_cap_target_allows_node(const capability_t *cap,
                                      const vfs_node_t *node) {
    if (!cap || !node) return 0;
    if (cap->target_object_id == VFS_NAMESPACE_OBJECT_ID) return 1;
    if (cap->target_object_id == node->object_id) return 1;
    if (node->mnt_context && node->mnt_context->root_node &&
        cap->target_object_id == node->mnt_context->root_node->object_id) {
        return 1;
    }
    return 0;
}

static int fs_fd_mount_generation_valid(const fd_slot_t *slot) {
    if (!slot || !slot->file.in_use || !slot->file.node) return 1;
    vfs_node_t *node = slot->file.node;
    if (!node->mnt_context) return 1;
    if (!node->mnt_context->active) return 0;
    if (node->mount_generation != node->mnt_context->mount_generation) return 0;
    return 1;
}

static int vfs_cap_allows_file(const fd_slot_t *slot,
                               const capability_t *caller_cap,
                               uint32_t required_rights) {
    if (!slot || !slot->file.in_use || !slot->file.node || !caller_cap) return 0;
    if (caller_cap->capability_id == 0u) return 0;

    const vfs_file_t *entry = &slot->file;
    if (entry->handle_cap.capability_id != caller_cap->capability_id) return 0;
    if (entry->handle_cap.owner_core_id != caller_cap->owner_core_id) return 0;
    if (entry->handle_cap.target_object_id != caller_cap->target_object_id) return 0;
    if ((caller_cap->rights_mask & required_rights) != required_rights) return 0;
    if ((entry->handle_cap.rights_mask & required_rights) != required_rights) return 0;

    if (!fs_cap_target_allows_node(caller_cap, entry->node) &&
        caller_cap->target_object_id != slot->auth_object_id) {
        return 0;
    }
    return 1;
}

static int walk_path_checked(vfs_node_t *start_node, const char *path,
                             vfs_node_t **out_node) {
    if (!start_node || !path || !out_node) return FS_ERR_INVALID;
    int rc = fs_validate_path_components(path);
    if (rc != 0) {
        fs_diag_invalid_path();
        return rc;
    }
    *out_node = NULL;

    vfs_node_t *current = start_node;
    const char *p = path;
    if (*p == '/') p++;
    if (*p == '\0') {
        *out_node = current;
        return 0;
    }

    while (*p != '\0') {
        size_t len = 0u;
        while (p[len] != '\0' && p[len] != '/') len++;
        if (len == 0u || len > BH_FS_MAX_NAME_LEN) {
            fs_diag_invalid_path();
            return (len > BH_FS_MAX_NAME_LEN) ? FS_ERR_NAME_TOO_LONG : FS_ERR_TRAVERSAL;
        }
        char component[BH_FS_MAX_NAME_LEN + 1u];
        for (size_t i = 0u; i < len; i++) component[i] = p[i];
        component[len] = '\0';

        if (current->flags != 2u || !current->ops || !current->ops->lookup) {
            return FS_ERR_NOT_FOUND;
        }
        current = current->ops->lookup(current, component);
        if (!current) return FS_ERR_NOT_FOUND;

        p += len;
        if (*p == '/') p++;
    }

    *out_node = current;
    return 0;
}

static int do_open_node(vfs_node_t *node, int flags, capability_t *caller_cap,
                        int *out_fd, int created, uint32_t parent_object_id) {
    uint32_t requested_rights = 0u;
    if (!node || !caller_cap || !out_fd) return FS_ERR_INVALID;
    if (!fs_cap_identity_valid(caller_cap)) {
        fs_diag_ownership_violation();
        return FS_ERR_DENIED;
    }

    if (flags & VFS_OPEN_READ) requested_rights |= 1u;
    if (flags & VFS_OPEN_WRITE) requested_rights |= 2u;

    if ((caller_cap->rights_mask & requested_rights) != requested_rights) {
        fs_diag_ownership_violation();
        return FS_ERR_DENIED;
    }

    if (!fs_cap_target_allows_node(caller_cap, node) &&
        !(created && caller_cap->target_object_id == parent_object_id)) {
        fs_diag_ownership_violation();
        return FS_ERR_DENIED;
    }

    if (node->flags == 2u && (flags & VFS_OPEN_WRITE)) {
        return FS_ERR_DENIED;
    }

    vfs_mount_t *mnt = node->mnt_context;
    if (mnt && (mnt->mount_flags & VFS_MOUNT_READONLY) && (flags & VFS_OPEN_WRITE)) {
        return FS_ERR_ROFS;
    }

    fs_fd_table_t *table = fs_table_get(caller_cap, 1);
    if (!table) return FS_ERR_NO_SPACE;

    int found_slot = -1;
    uint32_t assigned_generation = 0u;
    fs_lock(&table->lock);
    for (uint32_t i = 0u; i < BH_FS_MAX_OPEN_FILES; i++) {
        if (!table->files[i].file.in_use) {
            found_slot = (int)i;
            assigned_generation = table->next_generation[i];
            table->files[i].file.in_use = 1;
            table->files[i].file.flags = 0;
            table->files[i].file.offset = 0u;
            table->files[i].file.node = NULL;
            table->files[i].file.private_data = NULL;
            table->files[i].generation = assigned_generation;
            table->files[i].auth_object_id = caller_cap->target_object_id;
            break;
        }
    }
    fs_unlock(&table->lock);
    if (found_slot < 0) {
        fs_diag_resource_exhaustion();
        return FS_ERR_NO_SPACE;
    }

    fd_slot_t *slot = &table->files[found_slot];
    slot->file.flags = flags;
    slot->file.offset = 0u;
    slot->file.node = node;
    slot->file.private_data = NULL;
    slot->file.handle_cap = *caller_cap;
    slot->auth_object_id = caller_cap->target_object_id;

    if (node->ops && node->ops->open) {
        if (node->ops->open(node, &slot->file, flags) != 0) {
            fs_lock(&table->lock);
            slot->file.in_use = 0;
            slot->file.node = NULL;
            slot->file.private_data = NULL;
            slot->file.flags = 0;
            slot->file.offset = 0u;
            slot->generation = 0u;
            table->next_generation[found_slot] = fs_gen_next(assigned_generation);
            fs_unlock(&table->lock);
            return FS_ERR_FAILURE;
        }
    }

    *out_fd = (int)((assigned_generation << BH_FS_FD_SLOT_BITS) |
                    (uint32_t)found_slot);
    return 0;
}

int fsd_openat_file(int dirfd, const char *path, int flags,
                    capability_t *caller_cap, int *out_fd) {
    if (!path || !caller_cap || !out_fd) return FS_ERR_INVALID;
    if (!fs_cap_identity_valid(caller_cap)) {
        fs_diag_ownership_violation();
        return FS_ERR_DENIED;
    }

    int path_rc = fs_validate_path_components(path);
    if (path_rc != 0) {
        fs_diag_invalid_path();
        return path_rc;
    }
    if (path[0] == '\0') {
        fs_diag_invalid_path();
        return FS_ERR_INVALID;
    }

    vfs_node_t *start_node = NULL;
    const char *relative_path = path;
    int rc = 0;

    if (path[0] == '/') {
        rc = vfs_mount_resolve_ex(path, caller_cap, &start_node,
                                  &relative_path, NULL);
        if (rc != 0) return rc;
    } else if (dirfd == -100) { /* AT_FDCWD */
        rc = vfs_mount_resolve_ex("/", caller_cap, &start_node,
                                  &relative_path, NULL);
        if (rc != 0) return rc;
        relative_path = path;
    } else {
        if (dirfd < 0) return FS_ERR_INVALID;
        fs_fd_table_t *table = fs_table_get(caller_cap, 0);
        if (!table) return FS_ERR_NOT_FOUND;
        int slot_index = -1;
        rc = fs_slot_parse(table, dirfd, &slot_index);
        if (rc != 0) return rc;
        fd_slot_t *dir_slot = &table->files[slot_index];
        if (!vfs_cap_allows_file(dir_slot, caller_cap, 1u)) {
            fs_diag_ownership_violation();
            return FS_ERR_DENIED;
        }
        if (!dir_slot->file.node || dir_slot->file.node->flags != 2u) {
            return FS_ERR_NOT_FOUND;
        }
        start_node = dir_slot->file.node;
        relative_path = path;
    }

    vfs_node_t *node = NULL;
    rc = walk_path_checked(start_node, relative_path, &node);
    if (rc != 0 && rc != FS_ERR_NOT_FOUND) return rc;

    if (!node) {
        if ((flags & VFS_OPEN_CREAT) == 0) return FS_ERR_NOT_FOUND;

        if ((caller_cap->rights_mask & 2u) != 2u) {
            fs_diag_ownership_violation();
            return FS_ERR_DENIED;
        }

        char parent_path[BH_FS_MAX_PATH_BYTES];
        char leaf_name[BH_FS_MAX_NAME_LEN + 1u];
        rc = fs_split_parent_leaf(relative_path, parent_path, sizeof(parent_path),
                                  leaf_name, sizeof(leaf_name));
        if (rc != 0) {
            fs_diag_invalid_path();
            return rc;
        }

        vfs_node_t *parent_node = NULL;
        rc = walk_path_checked(start_node, parent_path, &parent_node);
        if (rc != 0) return rc;
        if (!parent_node) return FS_ERR_NOT_FOUND;
        if (parent_node->flags != 2u || !parent_node->ops ||
            !parent_node->ops->create) {
            return FS_ERR_FAILURE;
        }

        if (caller_cap->target_object_id != VFS_NAMESPACE_OBJECT_ID &&
            caller_cap->target_object_id != parent_node->object_id) {
            fs_diag_ownership_violation();
            return FS_ERR_DENIED;
        }

        if (parent_node->mnt_context &&
            (parent_node->mnt_context->mount_flags & VFS_MOUNT_READONLY)) {
            return FS_ERR_ROFS;
        }

        /* Check descriptor capacity before mutating the namespace. */
        if (!fs_table_has_free_slot(caller_cap)) return FS_ERR_NO_SPACE;

        int create_rc = parent_node->ops->create(parent_node, leaf_name, flags);
        if (create_rc != 0) {
            /* A denied creation must not leave a namespace side effect. */
            return FS_ERR_FAILURE;
        }

        node = parent_node->ops->lookup
                   ? parent_node->ops->lookup(parent_node, leaf_name)
                   : NULL;
        if (!node) {
            if (parent_node->ops->remove) {
                (void)parent_node->ops->remove(parent_node, leaf_name);
            }
            return FS_ERR_FAILURE;
        }

        int open_rc = do_open_node(node, flags, caller_cap, out_fd, 1,
                                   parent_node->object_id);
        if (open_rc != 0) {
            if (parent_node->ops->remove) {
                (void)parent_node->ops->remove(parent_node, leaf_name);
            }
        }
        return open_rc;
    }

    return do_open_node(node, flags, caller_cap, out_fd, 0, 0u);
}

int fsd_open_file(const char *path, int flags, capability_t *caller_cap,
                  int *out_fd) {
    return fsd_openat_file(-100, path, flags, caller_cap, out_fd);
}

int vfs_open(const char *path, int flags) {
    (void)path;
    (void)flags;
    /* Legacy no-capability entrypoint denied by default. */
    return -4;
}

int fsd_read_file(int fd, void *buffer, size_t size, capability_t *caller_cap) {
    if (!caller_cap || fd < 0) return -1;
    if (!fs_cap_identity_valid(caller_cap)) {
        fs_diag_ownership_violation();
        return -4;
    }
    fs_fd_table_t *table = fs_table_get(caller_cap, 0);
    if (!table) return FS_ERR_NOT_FOUND;
    int slot_index = -1;
    int rc = fs_slot_parse(table, fd, &slot_index);
    if (rc != 0) return rc;
    fd_slot_t *slot = &table->files[slot_index];
    if (!fs_fd_mount_generation_valid(slot)) {
        fs_diag_stale_reference();
        return FS_ERR_NOT_FOUND;
    }
    if (!slot->file.node || !slot->file.node->ops ||
        !slot->file.node->ops->read) {
        return FS_ERR_NOT_FOUND;
    }
    if ((slot->file.flags & VFS_OPEN_READ) == 0) return -3;
    if (!vfs_cap_allows_file(slot, caller_cap, 1u)) {
        fs_diag_ownership_violation();
        return -4;
    }
    if (size > 0u && !buffer) {
        fs_diag_io_validation_failure();
        return FS_ERR_INVALID;
    }
    if (size > (size_t)INT_MAX) {
        fs_diag_io_validation_failure();
        return FS_ERR_INVALID;
    }

    int bytes = slot->file.node->ops->read(&slot->file, slot->file.offset,
                                           buffer, size);
    if (bytes > 0) {
        if (slot->file.offset <= UINT64_MAX - (uint64_t)bytes) {
            slot->file.offset += (uint64_t)bytes;
        } else {
            slot->file.offset = UINT64_MAX;
        }
    }
    return bytes;
}

int vfs_read(int fd, void *buffer, size_t size) {
    (void)fd;
    (void)buffer;
    (void)size;
    return -4;
}

int fsd_write_file(int fd, const void *buffer, size_t size,
                   capability_t *caller_cap) {
    if (!caller_cap || fd < 0) return -1;
    if (!fs_cap_identity_valid(caller_cap)) {
        fs_diag_ownership_violation();
        return -4;
    }
    fs_fd_table_t *table = fs_table_get(caller_cap, 0);
    if (!table) return FS_ERR_NOT_FOUND;
    int slot_index = -1;
    int rc = fs_slot_parse(table, fd, &slot_index);
    if (rc != 0) return rc;
    fd_slot_t *slot = &table->files[slot_index];
    if (!fs_fd_mount_generation_valid(slot)) {
        fs_diag_stale_reference();
        return FS_ERR_NOT_FOUND;
    }
    if (!slot->file.node || !slot->file.node->ops ||
        !slot->file.node->ops->write) {
        return FS_ERR_NOT_FOUND;
    }
    if ((slot->file.flags & VFS_OPEN_WRITE) == 0) return -3;
    if (!vfs_cap_allows_file(slot, caller_cap, 2u)) {
        fs_diag_ownership_violation();
        return -4;
    }
    if (size > 0u && !buffer) {
        fs_diag_io_validation_failure();
        return FS_ERR_INVALID;
    }
    if (size > (size_t)INT_MAX) {
        fs_diag_io_validation_failure();
        return FS_ERR_INVALID;
    }
    if (slot->file.node->mnt_context &&
        (slot->file.node->mnt_context->mount_flags & VFS_MOUNT_READONLY)) {
        return FS_ERR_ROFS;
    }

    int bytes = slot->file.node->ops->write(&slot->file, slot->file.offset,
                                            buffer, size);
    if (bytes > 0) {
        if (slot->file.offset <= UINT64_MAX - (uint64_t)bytes) {
            slot->file.offset += (uint64_t)bytes;
        } else {
            slot->file.offset = UINT64_MAX;
        }
    }
    return bytes;
}

int vfs_write(int fd, const void *buffer, size_t size) {
    (void)fd;
    (void)buffer;
    (void)size;
    return -4;
}

int fsd_close_file(int fd, capability_t *caller_cap) {
    if (!caller_cap || fd < 0) return -1;
    if (!fs_cap_identity_valid(caller_cap)) {
        fs_diag_ownership_violation();
        return -4;
    }
    fs_fd_table_t *table = fs_table_get(caller_cap, 0);
    if (!table) return FS_ERR_NOT_FOUND;
    int slot_index = -1;
    int rc = fs_slot_parse(table, fd, &slot_index);
    if (rc != 0) return rc;
    fd_slot_t *slot = &table->files[slot_index];
    if (!vfs_cap_allows_file(slot, caller_cap, 0u)) {
        fs_diag_ownership_violation();
        return -4;
    }

    if (slot->file.node && slot->file.node->ops && slot->file.node->ops->close &&
        fs_fd_mount_generation_valid(slot)) {
        (void)slot->file.node->ops->close(&slot->file);
    }

    fs_lock(&table->lock);
    uint32_t generation = slot->generation;
    slot->file.node = NULL;
    slot->file.private_data = NULL;
    slot->file.flags = 0;
    slot->file.offset = 0u;
    slot->file.handle_cap.capability_id = 0u;
    slot->file.handle_cap.target_object_id = 0u;
    slot->file.handle_cap.rights_mask = 0u;
    slot->file.handle_cap.owner_core_id = 0u;
    slot->file.in_use = 0;
    slot->generation = 0u;
    slot->auth_object_id = 0u;
    table->next_generation[slot_index] = fs_gen_next(generation);
    fs_unlock(&table->lock);
    return 0;
}

int vfs_close(int fd) {
    (void)fd;
    return -4;
}

int fsd_release_context_by_id(uint32_t capability_id, uint32_t owner_id) {
    if (capability_id == 0u) {
        fs_diag_ownership_violation();
        return FS_ERR_DENIED;
    }
    capability_t key = {0};
    key.capability_id = capability_id;
    key.owner_core_id = owner_id;

    fs_lock(&g_fd_registry_lock);
    fs_fd_table_t *table = fs_table_find_locked(&key);
    if (!table) {
        fs_unlock(&g_fd_registry_lock);
        fs_diag_stale_reference();
        return FS_ERR_NOT_FOUND;
    }
    table->active = 0;
    table->capability_id = 0u;
    table->owner_id = 0u;
    fs_unlock(&g_fd_registry_lock);

    for (uint32_t i = 0u; i < BH_FS_MAX_OPEN_FILES; i++) {
        fd_slot_t *slot = &table->files[i];
        if (slot->file.in_use) {
            if (slot->file.node && slot->file.node->ops &&
                slot->file.node->ops->close) {
                (void)slot->file.node->ops->close(&slot->file);
            }
            slot->file.in_use = 0;
            slot->file.node = NULL;
            slot->file.private_data = NULL;
            slot->file.flags = 0;
            slot->file.offset = 0u;
            slot->file.handle_cap.capability_id = 0u;
            slot->file.handle_cap.target_object_id = 0u;
            slot->file.handle_cap.rights_mask = 0u;
            slot->file.handle_cap.owner_core_id = 0u;
            slot->generation = 0u;
            slot->auth_object_id = 0u;
        }
        table->next_generation[i] = fs_gen_next(table->next_generation[i]);
    }
    return 0;
}

int fsd_release_context(const capability_t *caller_cap) {
    if (!fs_cap_identity_valid(caller_cap)) {
        fs_diag_ownership_violation();
        return FS_ERR_DENIED;
    }
    return fsd_release_context_by_id(caller_cap->capability_id,
                                     caller_cap->owner_core_id);
}

uint32_t fsd_active_context_count(void) {
    uint32_t count = 0u;
    fs_lock(&g_fd_registry_lock);
    for (uint32_t i = 0u; i < BH_FS_MAX_FD_CONTEXTS; i++) {
        if (g_fd_tables[i].active) count++;
    }
    fs_unlock(&g_fd_registry_lock);
    return count;
}

uint32_t fsd_open_descriptor_count(void) {
    uint32_t count = 0u;
    fs_lock(&g_fd_registry_lock);
    for (uint32_t i = 0u; i < BH_FS_MAX_FD_CONTEXTS; i++) {
        if (!g_fd_tables[i].active) continue;
        for (uint32_t s = 0u; s < BH_FS_MAX_OPEN_FILES; s++) {
            if (g_fd_tables[i].files[s].file.in_use) count++;
        }
    }
    fs_unlock(&g_fd_registry_lock);
    return count;
}

size_t fsd_fd_table_memory_bytes(void) {
    return sizeof(g_fd_tables);
}

const fs_diag_counters_t *fsd_get_diagnostics(void) {
    return fs_diag_get();
}

void fsd_diagnostics_reset(void) {
    fs_diag_reset();
}

void fsd_test_reset_state(void) {
    for (uint32_t i = 0u; i < BH_FS_MAX_FD_CONTEXTS; i++) {
        if (g_fd_tables[i].active) {
            (void)fsd_release_context_by_id(g_fd_tables[i].capability_id,
                                            g_fd_tables[i].owner_id);
        }
    }
    fs_lock(&g_fd_registry_lock);
    for (uint32_t i = 0u; i < BH_FS_MAX_FD_CONTEXTS; i++) {
        g_fd_tables[i].capability_id = 0u;
        g_fd_tables[i].owner_id = 0u;
        g_fd_tables[i].active = 0;
        g_fd_tables[i].lock = 0u;
        for (uint32_t s = 0u; s < BH_FS_MAX_OPEN_FILES; s++) {
            g_fd_tables[i].files[s].file.in_use = 0;
            g_fd_tables[i].files[s].file.node = NULL;
            g_fd_tables[i].files[s].file.private_data = NULL;
            g_fd_tables[i].files[s].generation = 0u;
            g_fd_tables[i].files[s].auth_object_id = 0u;
            g_fd_tables[i].next_generation[s] = 0u;
        }
    }
    fs_unlock(&g_fd_registry_lock);
}

#ifdef TESTING
void vfs_file_test_reset_state(void) {
    fsd_test_reset_state();
}
#endif

static int fs_offset_add(uint64_t base, int64_t offset, int64_t *out) {
    if (offset >= 0) {
        uint64_t add = (uint64_t)offset;
        if (base > (uint64_t)INT64_MAX - add) return FS_ERR_INVALID;
        *out = (int64_t)(base + add);
        return 0;
    }
    uint64_t mag = (uint64_t)(-(offset + 1)) + 1u;
    if (base < mag) return FS_ERR_INVALID;
    uint64_t result = base - mag;
    if (result > (uint64_t)INT64_MAX) return FS_ERR_INVALID;
    *out = (int64_t)result;
    return 0;
}

int64_t fsd_lseek_file(int fd, int64_t offset, int whence,
                       capability_t *caller_cap) {
    if (!caller_cap || fd < 0) return -1;
    if (!fs_cap_identity_valid(caller_cap)) {
        fs_diag_ownership_violation();
        return -4;
    }
    fs_fd_table_t *table = fs_table_get(caller_cap, 0);
    if (!table) return FS_ERR_NOT_FOUND;
    int slot_index = -1;
    int rc = fs_slot_parse(table, fd, &slot_index);
    if (rc != 0) return rc;
    fd_slot_t *slot = &table->files[slot_index];
    if (!fs_fd_mount_generation_valid(slot)) {
        fs_diag_stale_reference();
        return FS_ERR_NOT_FOUND;
    }
    if (!slot->file.node) return FS_ERR_NOT_FOUND;
    if (!vfs_cap_allows_file(slot, caller_cap, 1u) &&
        !vfs_cap_allows_file(slot, caller_cap, 2u)) {
        fs_diag_ownership_violation();
        return -4;
    }

    int64_t new_offset = 0;
    if (whence == 0) { /* SEEK_SET */
        if (offset < 0) return FS_ERR_INVALID;
        new_offset = offset;
    } else if (whence == 1) { /* SEEK_CUR */
        if (fs_offset_add(slot->file.offset, offset, &new_offset) != 0) {
            return FS_ERR_INVALID;
        }
    } else if (whence == 2) { /* SEEK_END */
        if (slot->file.node->size > (uint64_t)INT64_MAX) {
            fs_diag_io_validation_failure();
            return FS_ERR_INVALID;
        }
        if (fs_offset_add(slot->file.node->size, offset, &new_offset) != 0) {
            return FS_ERR_INVALID;
        }
    } else {
        return -5;
    }

    if (new_offset < 0) return -6;
    slot->file.offset = (uint64_t)new_offset;
    return new_offset;
}

int64_t vfs_lseek(int fd, int64_t offset, int whence) {
    (void)fd;
    (void)offset;
    (void)whence;
    return -4;
}

int fsd_fstat_file(int fd, void *stat_buf, capability_t *caller_cap) {
    if (!caller_cap || fd < 0) return -1;
    if (!fs_cap_identity_valid(caller_cap)) {
        fs_diag_ownership_violation();
        return -4;
    }
    fs_fd_table_t *table = fs_table_get(caller_cap, 0);
    if (!table) return FS_ERR_NOT_FOUND;
    int slot_index = -1;
    int rc = fs_slot_parse(table, fd, &slot_index);
    if (rc != 0) return rc;
    fd_slot_t *slot = &table->files[slot_index];
    if (!fs_fd_mount_generation_valid(slot)) {
        fs_diag_stale_reference();
        return FS_ERR_NOT_FOUND;
    }
    if (!slot->file.node) return FS_ERR_NOT_FOUND;
    if (!vfs_cap_allows_file(slot, caller_cap, 1u)) {
        fs_diag_ownership_violation();
        return -4;
    }
    if (slot->file.node->ops && slot->file.node->ops->getattr) {
        return slot->file.node->ops->getattr(slot->file.node, stat_buf);
    }
    return -5;
}

int vfs_fstat(int fd, void *stat_buf) {
    (void)fd;
    (void)stat_buf;
    return -4;
}

static int resolve_parent_for_mutation(const char *path, capability_t *caller_cap,
                                       vfs_node_t **out_parent,
                                       char *out_leaf, size_t leaf_len) {
    if (!path || !caller_cap || !out_parent || !out_leaf) return FS_ERR_INVALID;
    if (!fs_cap_identity_valid(caller_cap)) {
        fs_diag_ownership_violation();
        return FS_ERR_DENIED;
    }
    int rc = fs_validate_path_components(path);
    if (rc != 0) {
        fs_diag_invalid_path();
        return rc;
    }

    char parent_path[BH_FS_MAX_PATH_BYTES];
    rc = fs_split_parent_leaf(path, parent_path, sizeof(parent_path),
                              out_leaf, leaf_len);
    if (rc != 0) {
        fs_diag_invalid_path();
        return rc;
    }

    vfs_node_t *mount_root = NULL;
    const char *relative_parent = parent_path;
    rc = vfs_mount_resolve_ex(parent_path, caller_cap, &mount_root,
                              &relative_parent, NULL);
    if (rc != 0) return rc;

    vfs_node_t *parent = NULL;
    rc = walk_path_checked(mount_root, relative_parent, &parent);
    if (rc != 0) return rc;
    if (!parent || parent->flags != 2u) return FS_ERR_NOT_FOUND;
    *out_parent = parent;
    return 0;
}

int vfs_mkdir(const char *path, int mode, capability_t *caller_cap) {
    (void)mode;
    if (!path || !caller_cap) return FS_ERR_INVALID;

    char leaf_name[BH_FS_MAX_NAME_LEN + 1u];
    vfs_node_t *parent = NULL;
    int rc = resolve_parent_for_mutation(path, caller_cap, &parent, leaf_name,
                                         sizeof(leaf_name));
    if (rc != 0) return rc;

    if (!parent->ops || !parent->ops->create) return FS_ERR_FAILURE;

    if ((caller_cap->rights_mask & 2u) != 2u) {
        fs_diag_ownership_violation();
        return FS_ERR_DENIED;
    }
    if (caller_cap->target_object_id != VFS_NAMESPACE_OBJECT_ID &&
        caller_cap->target_object_id != parent->object_id) {
        fs_diag_ownership_violation();
        return FS_ERR_DENIED;
    }
    if (parent->mnt_context &&
        (parent->mnt_context->mount_flags & VFS_MOUNT_READONLY)) {
        return FS_ERR_ROFS;
    }

    int create_rc = parent->ops->create(parent, leaf_name, 0x10);
    if (create_rc != 0) return FS_ERR_FAILURE;
    return 0;
}

int vfs_unlink(const char *path, capability_t *caller_cap) {
    if (!path || !caller_cap) return FS_ERR_INVALID;

    char leaf_name[BH_FS_MAX_NAME_LEN + 1u];
    vfs_node_t *parent = NULL;
    int rc = resolve_parent_for_mutation(path, caller_cap, &parent, leaf_name,
                                         sizeof(leaf_name));
    if (rc != 0) return rc;

    if (!parent->ops || !parent->ops->remove) return FS_ERR_FAILURE;

    if ((caller_cap->rights_mask & 2u) != 2u) {
        fs_diag_ownership_violation();
        return FS_ERR_DENIED;
    }
    if (caller_cap->target_object_id != VFS_NAMESPACE_OBJECT_ID &&
        caller_cap->target_object_id != parent->object_id) {
        fs_diag_ownership_violation();
        return FS_ERR_DENIED;
    }
    if (parent->mnt_context &&
        (parent->mnt_context->mount_flags & VFS_MOUNT_READONLY)) {
        return FS_ERR_ROFS;
    }

    int remove_rc = parent->ops->remove(parent, leaf_name);
    return (remove_rc == 0) ? 0 : FS_ERR_FAILURE;
}

struct dirent *vfs_readdir(int fd, uint32_t index, capability_t *caller_cap) {
    if (!caller_cap || fd < 0) return NULL;
    if (!fs_cap_identity_valid(caller_cap)) {
        fs_diag_ownership_violation();
        return NULL;
    }
    fs_fd_table_t *table = fs_table_get(caller_cap, 0);
    if (!table) return NULL;
    int slot_index = -1;
    if (fs_slot_parse(table, fd, &slot_index) != 0) return NULL;
    fd_slot_t *slot = &table->files[slot_index];
    if (!slot->file.node) return NULL;
    if ((slot->file.flags & VFS_OPEN_READ) == 0) return NULL;
    if (!vfs_cap_allows_file(slot, caller_cap, 1u)) {
        fs_diag_ownership_violation();
        return NULL;
    }
    if (slot->file.node->flags != 2u) return NULL;
    if (slot->file.node->ops && slot->file.node->ops->readdir) {
        return slot->file.node->ops->readdir(&slot->file, index);
    }
    return NULL;
}

/* Legacy no-capability entrypoints cannot identify a descriptor owner. */
int vfs_dup(int oldfd) {
    (void)oldfd;
    return -4;
}

int vfs_pipe(int pipefd[2]) {
    (void)pipefd;
    return -4;
}
