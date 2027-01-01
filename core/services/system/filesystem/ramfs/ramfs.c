#include "ramfs.h"
#include "fs/file.h"
#include "../fs_internal.h"
#include "../fs_diag.h"

#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#ifndef RAMFS_MAX_NODES
#ifdef CONFIG_RAMFS_MAX_NODES
#define RAMFS_MAX_NODES CONFIG_RAMFS_MAX_NODES
#else
#define RAMFS_MAX_NODES 1024u
#endif
#endif

#ifndef RAMFS_MAX_BYTES
#ifdef CONFIG_RAMFS_MAX_BYTES
#define RAMFS_MAX_BYTES CONFIG_RAMFS_MAX_BYTES
#else
#define RAMFS_MAX_BYTES (4u * 1024u * 1024u)
#endif
#endif

#ifndef RAMFS_MAX_FILE_SIZE
#define RAMFS_MAX_FILE_SIZE (1024u * 1024u)
#endif

#ifndef ENOSYS
#define ENOSYS 38
#endif

typedef struct ramfs_node {
    vfs_node_t vnode;
    char *data;
    size_t allocated_size;
    struct ramfs_node *next_sibling;
    struct ramfs_node *first_child;
    struct ramfs_node *detached_next;
    uint32_t refcount; /* tree link reference plus open descriptor references */
    uint32_t linked;   /* 1 while attached to the namespace tree */
} ramfs_internal_node_t;

static vfs_operations_t ramfs_ops;
static uint32_t g_next_object_id = 0x1000u;
static uint32_t g_live_nodes = 0u;
static uint32_t g_detached_nodes = 0u;
static uint32_t g_open_refs = 0u;
static size_t g_live_data_bytes = 0u;
static ramfs_internal_node_t *g_detached_head = NULL;

#ifdef BHARAT_FS_TESTING
static int g_alloc_fail_countdown = -1;
#endif

static void *ramfs_alloc(size_t size) {
#ifdef BHARAT_FS_TESTING
    if (g_alloc_fail_countdown == 0) {
        g_alloc_fail_countdown = -1;
        fs_diag_allocation_failure();
        return NULL;
    }
    if (g_alloc_fail_countdown > 0) g_alloc_fail_countdown--;
#endif
    void *ptr = malloc(size);
    if (!ptr) fs_diag_allocation_failure();
    return ptr;
}

static void *ramfs_realloc(void *ptr, size_t size) {
#ifdef BHARAT_FS_TESTING
    if (g_alloc_fail_countdown == 0) {
        g_alloc_fail_countdown = -1;
        fs_diag_allocation_failure();
        return NULL;
    }
    if (g_alloc_fail_countdown > 0) g_alloc_fail_countdown--;
#endif
    void *new_ptr = realloc(ptr, size);
    if (!new_ptr) fs_diag_allocation_failure();
    return new_ptr;
}

static void ramfs_free(void *ptr) {
    free(ptr);
}

static void ramfs_memcpy(void *dest, const void *src, size_t n) {
    char *d = (char *)dest;
    const char *s = (const char *)src;
    for (size_t i = 0u; i < n; i++) d[i] = s[i];
}

static void ramfs_memset(void *s, int c, size_t n) {
    char *p = (char *)s;
    for (size_t i = 0u; i < n; i++) p[i] = (char)c;
}

static int ramfs_name_is_component(const char *name, size_t max_len) {
    size_t len = 0u;
    if (!name || name[0] == '\0') return 0;
    while (name[len] != '\0') {
        if (len >= max_len) return 0;
        if (name[len] == '/') return 0;
        len++;
    }
    if (len == 1u && name[0] == '.') return 0;
    if (len == 2u && name[0] == '.' && name[1] == '.') return 0;
    return 1;
}

static int ramfs_streq(const char *a, const char *b) {
    size_t i = 0u;
    if (!a || !b) return 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) return 0;
        i++;
    }
    return a[i] == b[i];
}

static uint32_t ramfs_next_object_id(void) {
    uint32_t id = g_next_object_id++;
    if (g_next_object_id == 0u) g_next_object_id = 1u;
    if (id == 0u) id = ramfs_next_object_id();
    return id;
}

static ramfs_internal_node_t *create_ramfs_node(const char *name, int is_dir) {
    if (!name) return NULL;
    if (!(is_dir && ramfs_streq(name, "/"))) {
        if (!ramfs_name_is_component(name, BH_FS_MAX_NAME_LEN)) {
            fs_diag_invalid_path();
            return NULL;
        }
    }
    if (g_live_nodes >= RAMFS_MAX_NODES) {
        fs_diag_resource_exhaustion();
        return NULL;
    }

    ramfs_internal_node_t *node =
        (ramfs_internal_node_t *)ramfs_alloc(sizeof(ramfs_internal_node_t));
    if (!node) return NULL;
    ramfs_memset(node, 0, sizeof(ramfs_internal_node_t));

    size_t i = 0u;
    while (name[i] != '\0') {
        if (i >= sizeof(node->vnode.name) - 1u) {
            ramfs_free(node);
            fs_diag_invalid_path();
            return NULL;
        }
        node->vnode.name[i] = name[i];
        i++;
    }
    node->vnode.name[i] = '\0';

    node->vnode.flags = is_dir ? 2u : 1u;
    node->vnode.object_id = ramfs_next_object_id();
    node->vnode.fs_data = node;
    node->vnode.ops = &ramfs_ops;
    node->refcount = 1u;
    node->linked = 1u;
    g_live_nodes++;
    return node;
}

static void ramfs_node_release(ramfs_internal_node_t *node);

static void ramfs_free_single(ramfs_internal_node_t *node) {
    if (!node) return;
    /* Remove from detached list if present. */
    ramfs_internal_node_t **pp = &g_detached_head;
    while (*pp) {
        if (*pp == node) {
            *pp = node->detached_next;
            break;
        }
        pp = &(*pp)->detached_next;
    }
    node->detached_next = NULL;

    if (node->data) {
        if (g_live_data_bytes >= node->allocated_size) {
            g_live_data_bytes -= node->allocated_size;
        } else {
            g_live_data_bytes = 0u;
        }
        ramfs_free(node->data);
        node->data = NULL;
    }
    node->allocated_size = 0u;
    if (g_live_nodes > 0u) g_live_nodes--;
    ramfs_free(node);
}

static void ramfs_node_release(ramfs_internal_node_t *node) {
    if (!node) return;
    if (node->refcount == 0u) {
        fs_diag_stale_reference();
        return;
    }
    node->refcount--;
    if (node->refcount == 0u && node->linked == 0u) {
        if (g_detached_nodes > 0u) g_detached_nodes--;
        ramfs_free_single(node);
    }
}

static int ramfs_mount(vfs_mount_t *mnt, vfs_node_t *dev_node) {
    (void)dev_node;
    if (!mnt) return -1;
    ramfs_internal_node_t *root = create_ramfs_node("/", 1);
    if (!root) return -1;
    root->vnode.mnt_context = mnt;
    root->vnode.mount_generation = mnt ? mnt->mount_generation : 0u;
    mnt->root_node = &root->vnode;
    return 0;
}

int ramfs_mount_root(vfs_mount_t *mnt) {
    return ramfs_mount(mnt, NULL);
}

static vfs_node_t *ramfs_lookup(vfs_node_t *dir, const char *name) {
    if (!dir || dir->flags != 2u || !dir->fs_data) return NULL;
    if (!ramfs_name_is_component(name, BH_FS_MAX_NAME_LEN)) {
        fs_diag_invalid_path();
        return NULL;
    }
    ramfs_internal_node_t *pdir = (ramfs_internal_node_t *)dir->fs_data;
    ramfs_internal_node_t *child = pdir->first_child;
    while (child) {
        if (ramfs_streq(child->vnode.name, name)) {
            child->vnode.mnt_context = dir->mnt_context;
            child->vnode.mount_generation = dir->mnt_context ? dir->mnt_context->mount_generation : dir->mount_generation;
            return &child->vnode;
        }
        child = child->next_sibling;
    }
    return NULL;
}

static int ramfs_create(vfs_node_t *dir, const char *name, int flags) {
    if (!dir || dir->flags != 2u || !dir->fs_data || !name) return -1;
    if (!ramfs_name_is_component(name, BH_FS_MAX_NAME_LEN)) {
        fs_diag_invalid_path();
        return -1;
    }
    if (dir->mnt_context &&
        (dir->mnt_context->mount_flags & VFS_MOUNT_READONLY)) {
        return -1;
    }

    ramfs_internal_node_t *pdir = (ramfs_internal_node_t *)dir->fs_data;
    if (ramfs_lookup(dir, name)) return -1;

    ramfs_internal_node_t *new_node =
        create_ramfs_node(name, (flags & 0x10) != 0);
    if (!new_node) return -1;

    new_node->vnode.mnt_context = dir->mnt_context;
    new_node->vnode.mount_generation = dir->mnt_context ? dir->mnt_context->mount_generation : dir->mount_generation;
    new_node->next_sibling = pdir->first_child;
    pdir->first_child = new_node;
    return 0;
}

static int ramfs_open(vfs_node_t *node, vfs_file_t *file, int flags) {
    (void)flags;
    if (!node || !file || !node->fs_data) return -1;
    ramfs_internal_node_t *pnode = (ramfs_internal_node_t *)node->fs_data;
    if (pnode->refcount == 0u) {
        fs_diag_stale_reference();
        return -1;
    }
    if (pnode->refcount == UINT32_MAX) {
        fs_diag_resource_exhaustion();
        return -1;
    }
    pnode->refcount++;
    if (g_open_refs != UINT32_MAX) g_open_refs++;
    if (node->mnt_context) {
        if (node->mnt_context->refcount != UINT32_MAX) {
            node->mnt_context->refcount++;
        }
    }
    file->node = node;
    file->offset = 0u;
    return 0;
}

static int ramfs_close(vfs_file_t *file) {
    if (!file) return -1;
    vfs_node_t *node = file->node;
    file->node = NULL;
    if (file->private_data) {
        ramfs_free(file->private_data);
        file->private_data = NULL;
    }
    if (node && node->ops == &ramfs_ops && node->fs_data) {
        ramfs_internal_node_t *pnode = (ramfs_internal_node_t *)node->fs_data;
        if (node->mnt_context) {
            if (node->mnt_context->refcount > 0u) node->mnt_context->refcount--;
        }
        if (g_open_refs > 0u) g_open_refs--;
        ramfs_node_release(pnode);
    }
    return 0;
}

static int ramfs_read(vfs_file_t *file, uint64_t offset, void *buffer,
                      size_t size) {
    if (!file || !file->node || !file->node->fs_data || !buffer) return -1;
    ramfs_internal_node_t *pnode =
        (ramfs_internal_node_t *)file->node->fs_data;
    if (pnode->vnode.flags != 1u) return -1;
    if (size > (size_t)INT_MAX) {
        fs_diag_io_validation_failure();
        return -1;
    }
    if (offset >= pnode->vnode.size) return 0;

    size_t bytes_to_read = size;
    uint64_t remaining = pnode->vnode.size - offset;
    if ((uint64_t)bytes_to_read > remaining) {
        bytes_to_read = (size_t)remaining;
    }
    if (bytes_to_read == 0u) return 0;
    if (!pnode->data) return -1;
    ramfs_memcpy(buffer, pnode->data + (size_t)offset, bytes_to_read);
    return (int)bytes_to_read;
}

static int ramfs_write(vfs_file_t *file, uint64_t offset, const void *buffer,
                       size_t size) {
    if (!file || !file->node || !file->node->fs_data || !buffer) return -1;
    ramfs_internal_node_t *pnode =
        (ramfs_internal_node_t *)file->node->fs_data;
    if (pnode->vnode.flags != 1u) return -1;
    if (size == 0u) return 0;
    if (size > (size_t)INT_MAX) {
        fs_diag_io_validation_failure();
        return -1;
    }
    if (offset > UINT64_MAX - (uint64_t)size) {
        fs_diag_io_validation_failure();
        return -1;
    }

    uint64_t new_size64 = offset + (uint64_t)size;
    if (new_size64 > (uint64_t)RAMFS_MAX_FILE_SIZE) {
        fs_diag_io_validation_failure();
        return -1;
    }
    size_t new_size = (size_t)new_size64;

    if (new_size > pnode->allocated_size) {
        size_t old_alloc = pnode->allocated_size;
        size_t increase = new_size - old_alloc;
        if (increase > RAMFS_MAX_BYTES - g_live_data_bytes) {
            fs_diag_resource_exhaustion();
            return -1;
        }
        /* Charge before allocation. */
        g_live_data_bytes += increase;
        char *new_data = (char *)ramfs_realloc(pnode->data, new_size);
        if (!new_data) {
            /* Roll back charge on failure. */
            if (g_live_data_bytes >= increase) g_live_data_bytes -= increase;
            else g_live_data_bytes = 0u;
            fs_diag_allocation_failure();
            return -1;
        }
        pnode->data = new_data;
        pnode->allocated_size = new_size;
        ramfs_memset(pnode->data + old_alloc, 0, new_size - old_alloc);
    }

    if (offset > pnode->vnode.size) {
        size_t gap_start = (size_t)pnode->vnode.size;
        size_t gap_len = (size_t)offset - gap_start;
        ramfs_memset(pnode->data + gap_start, 0, gap_len);
    }

    ramfs_memcpy(pnode->data + (size_t)offset, buffer, size);
    if (new_size64 > pnode->vnode.size) {
        pnode->vnode.size = new_size64;
    }
    return (int)size;
}

static void ramfs_free_tree(ramfs_internal_node_t *node) {
    if (!node) return;
    ramfs_internal_node_t *child = node->first_child;
    while (child) {
        ramfs_internal_node_t *next = child->next_sibling;
        ramfs_free_tree(child);
        child = next;
    }
    node->first_child = NULL;
    node->linked = 0u;
    node->refcount = 0u;
    ramfs_free_single(node);
}

static int ramfs_tree_has_open_refs(ramfs_internal_node_t *node) {
    if (!node) return 0;
    if (node->refcount != 1u || node->linked == 0u) return 1;
    ramfs_internal_node_t *child = node->first_child;
    while (child) {
        if (ramfs_tree_has_open_refs(child)) return 1;
        child = child->next_sibling;
    }
    return 0;
}

static int ramfs_detached_has_open_refs(vfs_mount_t *mnt) {
    ramfs_internal_node_t *node = g_detached_head;
    while (node) {
        if (node->vnode.mnt_context == mnt && node->refcount > 0u) {
            return 1;
        }
        node = node->detached_next;
    }
    return 0;
}

static int ramfs_unmount(vfs_mount_t *mnt) {
    if (!mnt || !mnt->root_node || !mnt->root_node->fs_data) return -1;
    ramfs_internal_node_t *root =
        (ramfs_internal_node_t *)mnt->root_node->fs_data;
    if (mnt->refcount != 0u) {
        fs_diag_stale_reference();
        return FS_ERR_BUSY;
    }
    if (ramfs_tree_has_open_refs(root)) {
        fs_diag_stale_reference();
        return FS_ERR_BUSY;
    }
    if (ramfs_detached_has_open_refs(mnt)) {
        fs_diag_stale_reference();
        return FS_ERR_BUSY;
    }
    ramfs_free_tree(root);
    mnt->root_node = NULL;
    return 0;
}

static int ramfs_remove(vfs_node_t *dir, const char *name) {
    if (!dir || dir->flags != 2u || !dir->fs_data) return -1;
    if (!ramfs_name_is_component(name, BH_FS_MAX_NAME_LEN)) {
        fs_diag_invalid_path();
        return -1;
    }
    if (dir->mnt_context &&
        (dir->mnt_context->mount_flags & VFS_MOUNT_READONLY)) {
        return -1;
    }

    ramfs_internal_node_t *pdir = (ramfs_internal_node_t *)dir->fs_data;
    ramfs_internal_node_t *child = pdir->first_child;
    ramfs_internal_node_t *prev = NULL;

    while (child) {
        if (ramfs_streq(child->vnode.name, name)) {
            if (child->vnode.flags == 2u && child->first_child != NULL) {
                return -1; /* directory not empty */
            }
            if (child->refcount == 0u) {
                fs_diag_stale_reference();
                return -1;
            }
            if (prev) {
                prev->next_sibling = child->next_sibling;
            } else {
                pdir->first_child = child->next_sibling;
            }
            child->next_sibling = NULL;
            uint32_t before_remove = child->refcount;
            child->linked = 0u;
            if (before_remove > 1u) {
                child->detached_next = g_detached_head;
                g_detached_head = child;
                g_detached_nodes++;
            }
            ramfs_node_release(child);
            return 0;
        }
        prev = child;
        child = child->next_sibling;
    }
    return -1;
}

static struct dirent *ramfs_readdir(vfs_file_t *file, uint32_t index) {
    if (!file || !file->node || file->node->flags != 2u ||
        !file->node->fs_data) {
        return NULL;
    }
    ramfs_internal_node_t *pdir =
        (ramfs_internal_node_t *)file->node->fs_data;
    ramfs_internal_node_t *child = pdir->first_child;

    uint32_t i = 0u;
    while (child) {
        if (i == index) {
            if (!file->private_data) {
                file->private_data = ramfs_alloc(sizeof(struct dirent));
                if (!file->private_data) return NULL;
            }
            struct dirent *d = (struct dirent *)file->private_data;
            ramfs_memset(d, 0, sizeof(struct dirent));
            d->d_ino = child->vnode.object_id;
            size_t k = 0u;
            while (child->vnode.name[k] != '\0' &&
                   k < sizeof(d->d_name) - 1u) {
                d->d_name[k] = child->vnode.name[k];
                k++;
            }
            d->d_name[k] = '\0';
            return d;
        }
        child = child->next_sibling;
        i++;
    }
    return NULL;
}

static int ramfs_getattr(vfs_node_t *node, void *stat_buf) {
    (void)node;
    (void)stat_buf;
    return -ENOSYS;
}

static vfs_operations_t ramfs_ops = {
    .mount = ramfs_mount,
    .unmount = ramfs_unmount,
    .lookup = ramfs_lookup,
    .create = ramfs_create,
    .remove = ramfs_remove,
    .open = ramfs_open,
    .close = ramfs_close,
    .read = ramfs_read,
    .write = ramfs_write,
    .readdir = ramfs_readdir,
    .getattr = ramfs_getattr,
};

int ramfs_init(void) {
    vfs_driver_info_t info = {
        .name = "ramfs",
        .backend_type = VFS_BACKEND_PSEUDO,
    };
    return vfs_register_driver(&info);
}

#ifdef BHARAT_FS_TESTING
void ramfs_test_fail_alloc_after(int successful_allocs) {
    g_alloc_fail_countdown = successful_allocs;
}

uint32_t ramfs_test_live_node_count(void) {
    return g_live_nodes;
}

uint32_t ramfs_test_live_data_bytes(void) {
    return (uint32_t)g_live_data_bytes;
}
#endif

vfs_node_t *ramfs_create_instance(void) {
    ramfs_internal_node_t *root = create_ramfs_node("/", 1);
    if (!root) return NULL;
    root->vnode.mnt_context = NULL;
    return &root->vnode;
}

size_t ramfs_node_count(void) {
    return (size_t)g_live_nodes;
}

size_t ramfs_allocated_bytes(void) {
    return g_live_data_bytes;
}

size_t ramfs_detached_node_count(void) {
    return (size_t)g_detached_nodes;
}

size_t ramfs_open_ref_count(void) {
    return (size_t)g_open_refs;
}

#ifdef TESTING
void ramfs_test_reset_state(void) {
    g_live_nodes = 0u;
    g_detached_nodes = 0u;
    g_open_refs = 0u;
    g_live_data_bytes = 0u;
    g_detached_head = NULL;
#ifdef BHARAT_FS_TESTING
    g_alloc_fail_countdown = -1;
#endif
    g_next_object_id = 0x1000u;
}
#endif
