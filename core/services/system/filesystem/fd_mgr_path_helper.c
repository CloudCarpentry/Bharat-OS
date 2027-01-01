#include "fs_internal.h"

#include <stddef.h>
#include <stdint.h>

static int fs_component_is_invalid(const char *start, size_t len) {
    if (len == 0u) return 1;
    if (len > BH_FS_MAX_NAME_LEN) return 1;
    if (len == 1u && start[0] == '.') return 1;
    if (len == 2u && start[0] == '.' && start[1] == '.') return 1;
    return 0;
}

/*
 * Validate a virtual filesystem path without normalising or truncating it.
 * An empty path and "/" are accepted here; callers decide whether a leaf is
 * required. Parent-directory traversal, "." components, empty components
 * (double/trailing slashes) and overlong components are rejected.
 */
int fs_validate_path_components(const char *path) {
    size_t total = 0u;
    size_t i = 0u;

    if (!path) return FS_ERR_INVALID;

    while (path[total] != '\0') {
        if (total >= BH_FS_MAX_PATH_BYTES) return FS_ERR_NAME_TOO_LONG;
        total++;
    }
    if (total == 0u) return 0;

    /* Absolute paths have one leading slash; "//" is an empty component. */
    if (path[0] == '/') {
        i = 1u;
        if (path[i] == '/') {
            return FS_ERR_TRAVERSAL;
        }
        if (path[i] == '\0') {
            return 0; /* root */
        }
    }

    while (i < total) {
        size_t start = i;
        size_t len = 0u;

        while (i < total && path[i] != '/') {
            i++;
            len++;
        }
        if (fs_component_is_invalid(path + start, len)) {
            if (len > BH_FS_MAX_NAME_LEN) return FS_ERR_NAME_TOO_LONG;
            return FS_ERR_TRAVERSAL;
        }
        if (i < total) {
            /* Consume separator. */
            i++;
            if (i == total) {
                return FS_ERR_TRAVERSAL; /* trailing slash */
            }
            if (path[i] == '/') {
                return FS_ERR_TRAVERSAL; /* empty component */
            }
        }
    }
    return 0;
}

int fs_split_parent_leaf(const char *path,
                         char *parent_path, size_t parent_len,
                         char *leaf_name, size_t leaf_len) {
    size_t total = 0u;
    size_t last_slash = 0u;
    int have_slash = 0;
    int rc;

    if (!path || !parent_path || !leaf_name || parent_len == 0u || leaf_len == 0u) {
        return FS_ERR_INVALID;
    }

    rc = fs_validate_path_components(path);
    if (rc != 0) return rc;

    while (path[total] != '\0') total++;
    if (total == 0u) return FS_ERR_TRAVERSAL;

    for (size_t i = total; i > 0u; i--) {
        if (path[i - 1u] == '/') {
            last_slash = i - 1u;
            have_slash = 1;
            break;
        }
    }

    if (have_slash) {
        size_t leaf_start = last_slash + 1u;
        size_t leaf_size = total - leaf_start;
        if (leaf_size == 0u || leaf_size > BH_FS_MAX_NAME_LEN) {
            return (leaf_size > BH_FS_MAX_NAME_LEN) ? FS_ERR_NAME_TOO_LONG : FS_ERR_TRAVERSAL;
        }
        if (fs_component_is_invalid(path + leaf_start, leaf_size)) {
            return FS_ERR_TRAVERSAL;
        }
        if (leaf_size + 1u > leaf_len) return FS_ERR_NAME_TOO_LONG;
        for (size_t i = 0u; i < leaf_size; i++) {
            leaf_name[i] = path[leaf_start + i];
        }
        leaf_name[leaf_size] = '\0';

        if (last_slash == 0u) {
            if (2u > parent_len) return FS_ERR_NAME_TOO_LONG;
            parent_path[0] = '/';
            parent_path[1] = '\0';
        } else {
            if (last_slash + 1u > parent_len) return FS_ERR_NAME_TOO_LONG;
            for (size_t i = 0u; i < last_slash; i++) {
                parent_path[i] = path[i];
            }
            parent_path[last_slash] = '\0';
        }
    } else {
        size_t leaf_size = total;
        if (leaf_size > BH_FS_MAX_NAME_LEN) return FS_ERR_NAME_TOO_LONG;
        if (fs_component_is_invalid(path, leaf_size)) {
            return FS_ERR_TRAVERSAL;
        }
        if (leaf_size + 1u > leaf_len) return FS_ERR_NAME_TOO_LONG;
        for (size_t i = 0u; i < leaf_size; i++) {
            leaf_name[i] = path[i];
        }
        leaf_name[leaf_size] = '\0';
        if (2u > parent_len) return FS_ERR_NAME_TOO_LONG;
        parent_path[0] = '/';
        parent_path[1] = '\0';
    }
    return 0;
}

/* Legacy helper retained for source compatibility. It now fails closed by
 * emitting empty strings when a path is invalid or would be truncated. */
void split_path(const char *full_path, char *parent_path, char *leaf_name,
                size_t max_len) {
    if (!parent_path || !leaf_name || max_len == 0u) return;
    parent_path[0] = '\0';
    leaf_name[0] = '\0';
    if (fs_split_parent_leaf(full_path, parent_path, max_len,
                             leaf_name, max_len) != 0) {
        parent_path[0] = '\0';
        leaf_name[0] = '\0';
    }
}
