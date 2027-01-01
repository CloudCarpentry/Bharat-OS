#include "ramfs.h"
#include "fs/mount.h"
#include <stdlib.h>
#include <string.h>
#include "fs/file.h"

// Configurable resource budgets.  Host tests may override these macros.
#ifndef CONFIG_RAMFS_MAX_NODES
#if defined(BHARAT_PROFILE_RTOS) || defined(BHARAT_MPU) || defined(BHARAT_MMU_LITE)
#define CONFIG_RAMFS_MAX_NODES 64u
#else
#define CONFIG_RAMFS_MAX_NODES 1024u
#endif
#endif

#ifndef CONFIG_RAMFS_MAX_BYTES
#if defined(BHARAT_PROFILE_RTOS) || defined(BHARAT_MPU) || defined(BHARAT_MMU_LITE)
#define CONFIG_RAMFS_MAX_BYTES (64u * 1024u)
#else
#define CONFIG_RAMFS_MAX_BYTES (4u * 1024u * 1024u)
#endif
#endif

typedef struct ramfs_node {
    vfs_node_t vnode;
    char* data;
    size_t allocated_size;
    struct ramfs_node* next_sibling;
    struct ramfs_node* first_child;
    uint32_t refcount;
    uint8_t detached;
} ramfs_internal_node_t;

static vfs_operations_t ramfs_ops;

static size_t g_ramfs_node_count = 0;
static size_t g_ramfs_allocated_bytes = 0;
static size_t g_ramfs_detached_nodes = 0;

static void ramfs_memcpy(void *dest, const void *src, size_t n) {
    char *d = (char*)dest;
    const char *s = (const char*)src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];
}

static void ramfs_memset(void *s, int c, size_t n) {
    char *p = (char*)s;
    for (size_t i = 0; i < n; i++) p[i] = (char)c;
}

static int vfs_streq(const char *a, const char *b) {
    size_t i = 0;
    if (!a || !b) return 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) return 0;
        i++;
    }
    return a[i] == b[i];
}

static void free_node_recursive(ramfs_internal_node_t* node);

static ramfs_internal_node_t* create_ramfs_node(const char* name, int is_dir) {
    if (!name) return NULL;
    if (g_ramfs_node_count >= CONFIG_RAMFS_MAX_NODES) return NULL;

    ramfs_internal_node_t* node = (ramfs_internal_node_t*)malloc(sizeof(ramfs_internal_node_t));
    if (!node) return NULL;
    ramfs_memset(node, 0, sizeof(ramfs_internal_node_t));

    size_t i = 0;
    while (name[i] != '\0') {
        if (i >= sizeof(node->vnode.name) - 1) {
            free(node);
            return NULL;
        }
        node->vnode.name[i] = name[i];
        i++;
    }
    node->vnode.name[i] = '\0';

    node->vnode.flags = is_dir ? 2 : 1;
    node->vnode.fs_data = node;
    node->vnode.ops = &ramfs_ops;
    node->refcount = 1u;
    node->detached = 0u;

    g_ramfs_node_count++;
    return node;
}

static int ramfs_mount(vfs_mount_t* mnt, vfs_node_t* dev_node) {
    (void)dev_node;
    ramfs_internal_node_t* root = create_ramfs_node("/", 1);
    if (!root) return -1;
    mnt->root_node = &root->vnode;
    return 0;
}

static int ramfs_unmount(vfs_mount_t* mnt) {
    if (!mnt || !mnt->root_node) return 0;
    ramfs_internal_node_t* root = (ramfs_internal_node_t*)mnt->root_node->fs_data;
    free_node_recursive(root);
    mnt->root_node = NULL;
    return 0;
}

static vfs_node_t* ramfs_lookup(vfs_node_t* dir, const char* name) {
    if (!dir || dir->flags != 2 || !name) return NULL;
    ramfs_internal_node_t* pdir = (ramfs_internal_node_t*)dir->fs_data;
    ramfs_internal_node_t* child = pdir->first_child;
    while (child) {
        if (vfs_streq(child->vnode.name, name)) {
            return &child->vnode;
        }
        child = child->next_sibling;
    }
    return NULL;
}

static int ramfs_create(vfs_node_t* dir, const char* name, int flags) {
    if (!dir || dir->flags != 2 || !name) return -1;
    ramfs_internal_node_t* pdir = (ramfs_internal_node_t*)dir->fs_data;

    if (ramfs_lookup(dir, name)) return -1;

    ramfs_internal_node_t* new_node = create_ramfs_node(name, flags & 0x10);
    if (!new_node) return -1;

    new_node->next_sibling = pdir->first_child;
    pdir->first_child = new_node;
    return 0;
}

static int ramfs_open(vfs_node_t* node, vfs_file_t* file, int flags) {
    (void)flags;
    if (!node || !file) return -1;
    ramfs_internal_node_t* pnode = (ramfs_internal_node_t*)node->fs_data;
    if (!pnode) return -1;
    pnode->refcount++;
    file->node = node;
    file->offset = 0;
    return 0;
}

static int ramfs_close(vfs_file_t* file) {
    if (!file) return 0;
    if (file->private_data) {
        free(file->private_data);
        file->private_data = NULL;
    }
    if (file->node) {
        ramfs_internal_node_t* pnode = (ramfs_internal_node_t*)file->node->fs_data;
        if (pnode && pnode->refcount > 0u) {
            pnode->refcount--;
            if (pnode->detached && pnode->refcount == 0u) {
                free_node_recursive(pnode);
            }
        }
        file->node = NULL;
    }
    return 0;
}

static int ramfs_read(vfs_file_t* file, uint64_t offset, void* buffer, size_t size) {
    if (!file || !file->node || !buffer) return -1;
    ramfs_internal_node_t* pnode = (ramfs_internal_node_t*)file->node->fs_data;

    if (offset >= pnode->vnode.size) return 0;

    size_t bytes_to_read = size;
    if (offset + size > pnode->vnode.size) {
        bytes_to_read = pnode->vnode.size - (size_t)offset;
    }

    ramfs_memcpy(buffer, pnode->data + offset, bytes_to_read);
    return (int)bytes_to_read;
}

static int ramfs_write(vfs_file_t* file, uint64_t offset, const void* buffer, size_t size) {
    if (!file || !file->node || !buffer) return -1;
    ramfs_internal_node_t* pnode = (ramfs_internal_node_t*)file->node->fs_data;

    if (size == 0) return 0;

    if (offset > ~(size_t)0 - size) return -1;

    size_t new_size = offset + size;
    if (new_size > pnode->allocated_size) {
        char* new_data = (char*)realloc(pnode->data, new_size);
        if (!new_data) return -1;

        size_t old_alloc = pnode->allocated_size;
        size_t delta = new_size - old_alloc;
        if (g_ramfs_allocated_bytes + delta > CONFIG_RAMFS_MAX_BYTES) {
            /* Roll back the allocation charge. */
            free(new_data);
            return -1;
        }

        pnode->data = new_data;
        if (new_size > old_alloc) {
            ramfs_memset(pnode->data + old_alloc, 0, new_size - old_alloc);
        }
        g_ramfs_allocated_bytes += delta;
        pnode->allocated_size = new_size;
    }

    if (offset > pnode->vnode.size) {
        ramfs_memset(pnode->data + pnode->vnode.size, 0, offset - pnode->vnode.size);
    }

    ramfs_memcpy(pnode->data + offset, buffer, size);
    if (new_size > pnode->vnode.size) {
        pnode->vnode.size = new_size;
    }

    return (int)size;
}

static void free_node_recursive(ramfs_internal_node_t* node) {
    if (!node) return;

    ramfs_internal_node_t* child = node->first_child;
    while (child) {
        ramfs_internal_node_t* next = child->next_sibling;
        free_node_recursive(child);
        child = next;
    }

    if (node->data) {
        if (g_ramfs_allocated_bytes >= node->allocated_size) {
            g_ramfs_allocated_bytes -= node->allocated_size;
        } else {
            g_ramfs_allocated_bytes = 0;
        }
        free(node->data);
        node->data = NULL;
    }

    if (node->detached && g_ramfs_detached_nodes > 0u) {
        g_ramfs_detached_nodes--;
    }

    if (g_ramfs_node_count > 0u) {
        g_ramfs_node_count--;
    }
    free(node);
}

static int ramfs_remove(vfs_node_t* dir, const char* name) {
    if (!dir || dir->flags != 2 || !name) return -1;
    ramfs_internal_node_t* pdir = (ramfs_internal_node_t*)dir->fs_data;
    ramfs_internal_node_t* child = pdir->first_child;
    ramfs_internal_node_t* prev = NULL;

    while (child) {
        if (vfs_streq(child->vnode.name, name)) {
            if (child->first_child != NULL) {
                return -1; /* Directory not empty. */
            }

            if (prev) {
                prev->next_sibling = child->next_sibling;
            } else {
                pdir->first_child = child->next_sibling;
            }

            child->detached = 1u;
            if (child->refcount > 0u) {
                child->refcount--;
            }
            if (child->refcount > 0u) {
                g_ramfs_detached_nodes++;
                return 0;
            }

            free_node_recursive(child);
            return 0;
        }
        prev = child;
        child = child->next_sibling;
    }
    return -1;
}

static struct dirent* ramfs_readdir(vfs_file_t* file, uint32_t index) {
    if (!file || !file->node || file->node->flags != 2) return NULL;
    ramfs_internal_node_t* pdir = (ramfs_internal_node_t*)file->node->fs_data;
    ramfs_internal_node_t* child = pdir->first_child;

    uint32_t i = 0;
    while (child) {
        if (i == index) {
            if (!file->private_data) {
                file->private_data = malloc(sizeof(struct dirent));
                if (!file->private_data) return NULL;
            }
            struct dirent* d = (struct dirent*)file->private_data;
            d->d_ino = child->vnode.inode;
            size_t k = 0;
            while (child->vnode.name[k] != '\0' && k < sizeof(d->d_name) - 1) {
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

static int ramfs_getattr(vfs_node_t* node, void* stat_buf) {
    (void)node;
    (void)stat_buf;
    return -38;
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

vfs_node_t* ramfs_create_instance(void) {
    ramfs_internal_node_t* root = create_ramfs_node("/", 1);
    if (!root) return NULL;
    return &root->vnode;
}

size_t ramfs_node_count(void) {
    return g_ramfs_node_count;
}

size_t ramfs_allocated_bytes(void) {
    return g_ramfs_allocated_bytes;
}

size_t ramfs_detached_node_count(void) {
    return g_ramfs_detached_nodes;
}

#ifdef TESTING
void ramfs_test_reset_state(void) {
    g_ramfs_node_count = 0;
    g_ramfs_allocated_bytes = 0;
    g_ramfs_detached_nodes = 0;
}
#endif