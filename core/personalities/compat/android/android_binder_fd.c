#include "compat/android/android_binder_fd.h"
#include <stddef.h>
#include <string.h>

void android_binder_fd_table_init(android_binder_fd_table_t* table) {
    if (!table) {
        return;
    }
    memset(table, 0, sizeof(*table));
}

int android_binder_fd_to_linux_errno(int proto_rc) {
    if (proto_rc == ANDROID_BINDER_PROTO_OK) {
        return 0;
    }
    switch (proto_rc) {
        case ANDROID_BINDER_PROTO_ERR_FAULT:
            return -ANDROID_BINDER_FD_ERRNO_EFAULT;
        case ANDROID_BINDER_PROTO_ERR_NO_SPACE:
        case ANDROID_BINDER_PROTO_ERR_LIMIT:
        case ANDROID_BINDER_PROTO_ERR_PAYLOAD_LIMIT:
        case ANDROID_BINDER_PROTO_ERR_INVALID_PAYLOAD:
            return -ANDROID_BINDER_FD_ERRNO_ENOMEM;
        case ANDROID_BINDER_PROTO_ERR_QUEUE_FULL:
        case ANDROID_BINDER_PROTO_ERR_OUTPUT_FULL:
            return -ANDROID_BINDER_FD_ERRNO_EAGAIN;
        case ANDROID_BINDER_PROTO_ERR_BAD_HANDLE:
        case ANDROID_BINDER_PROTO_ERR_STALE_HANDLE:
            return -ANDROID_BINDER_FD_ERRNO_EBADF;
        case ANDROID_BINDER_PROTO_ERR_ACCESS_DENIED:
            return -ANDROID_BINDER_FD_ERRNO_EACCES;
        case ANDROID_BINDER_PROTO_ERR_BUSY:
            return -ANDROID_BINDER_FD_ERRNO_EBUSY;
        case ANDROID_BINDER_PROTO_ERR_UNSUPPORTED:
            return -ANDROID_BINDER_FD_ERRNO_ENOSYS;
        case ANDROID_BINDER_PROTO_ERR_STALE_CONTEXT:
            return -ANDROID_BINDER_FD_ERRNO_ESTALE;
        case ANDROID_BINDER_PROTO_ERR_CORE:
            return -ANDROID_BINDER_FD_ERRNO_EIO;
        case ANDROID_BINDER_PROTO_ERR_DOMAIN:
            /* A cross-domain handle request is an access failure. */
            return -ANDROID_BINDER_FD_ERRNO_EACCES;
        case ANDROID_BINDER_PROTO_ERR_INVALID_PARAM:
        case ANDROID_BINDER_PROTO_ERR_BAD_COMMAND:
        case ANDROID_BINDER_PROTO_ERR_TRUNCATED:
        case ANDROID_BINDER_PROTO_ERR_OVERFLOW:
        case ANDROID_BINDER_PROTO_ERR_MALFORMED:
        case ANDROID_BINDER_PROTO_ERR_THREAD_EXIT:
        case ANDROID_BINDER_PROTO_ERR_BAD_ABI:
        case ANDROID_BINDER_PROTO_ERR_BAD_DOMAIN:
        case ANDROID_BINDER_PROTO_ERR_NOT_CONFIGURED:
        case ANDROID_BINDER_PROTO_ERR_NO_PENDING_CALL:
        default:
            return -ANDROID_BINDER_FD_ERRNO_EINVAL;
    }
}

uint32_t android_binder_fd_domain_from_path(const char* path) {
    if (!path) {
        return 0xFFFFFFFFU;
    }
    if (strcmp(path, "binder") == 0 || strcmp(path, "/dev/binder") == 0) {
        return ANDROID_BINDER_DOMAIN_BINDER;
    }
    if (strcmp(path, "hwbinder") == 0 || strcmp(path, "/dev/hwbinder") == 0) {
        return ANDROID_BINDER_DOMAIN_HWBINDER;
    }
    if (strcmp(path, "vndbinder") == 0 || strcmp(path, "/dev/vndbinder") == 0) {
        return ANDROID_BINDER_DOMAIN_VNDBINDER;
    }
    return 0xFFFFFFFFU;
}

static int fd_slot_valid(const android_binder_fd_table_t* table, int fd) {
    if (!table || fd < 0 || (uint32_t)fd >= ANDROID_BINDER_FD_MAX_DESCRIPTORS) {
        return 0;
    }
    const android_binder_fd_slot_t* slot = &table->fds[fd];
    if (!slot->in_use || slot->file_index < 0 ||
        (uint32_t)slot->file_index >= ANDROID_BINDER_FD_MAX_OPEN_FILES) {
        return 0;
    }
    return table->files[slot->file_index].in_use;
}

static int fd_alloc_slot(android_binder_fd_table_t* table) {
    for (uint32_t i = 0; i < ANDROID_BINDER_FD_MAX_DESCRIPTORS; i++) {
        if (!table->fds[i].in_use) {
            return (int)i;
        }
    }
    return -1;
}

static int fd_alloc_file(android_binder_fd_table_t* table) {
    for (uint32_t i = 0; i < ANDROID_BINDER_FD_MAX_OPEN_FILES; i++) {
        if (!table->files[i].in_use) {
            return (int)i;
        }
    }
    return -1;
}

int android_binder_fd_open(android_binder_fd_table_t* table,
                           const char* device_path,
                           const android_binder_protocol_config_t* cfg) {
    if (!table || !cfg) {
        return -ANDROID_BINDER_FD_ERRNO_EINVAL;
    }
    uint32_t domain = android_binder_fd_domain_from_path(device_path);
    if (domain == 0xFFFFFFFFU) {
        return -ANDROID_BINDER_FD_ERRNO_ENOENT;
    }
    int fd = fd_alloc_slot(table);
    if (fd < 0) {
        return -ANDROID_BINDER_FD_ERRNO_EMFILE;
    }
    int file_index = fd_alloc_file(table);
    if (file_index < 0) {
        return -ANDROID_BINDER_FD_ERRNO_EMFILE;
    }

    android_binder_fd_file_t* file = &table->files[file_index];
    memset(file, 0, sizeof(*file));

    android_binder_protocol_config_t local = *cfg;
    local.domain = domain;
    int rc = android_binder_protocol_init(&file->proto, &local);
    if (rc != ANDROID_BINDER_PROTO_OK) {
        return android_binder_fd_to_linux_errno(rc);
    }

    file->in_use = 1;
    file->domain = domain;
    file->ref_count = 1U;
    file->open_id = ++table->next_open_id;

    table->fds[fd].in_use = 1;
    table->fds[fd].file_index = file_index;
    return fd;
}

int android_binder_fd_dup(android_binder_fd_table_t* table, int fd) {
    if (!fd_slot_valid(table, fd)) {
        return -ANDROID_BINDER_FD_ERRNO_EBADF;
    }
    android_binder_fd_file_t* file =
        &table->files[table->fds[fd].file_index];
    if (file->ref_count >= ANDROID_BINDER_FD_MAX_REFERENCES) {
        return -ANDROID_BINDER_FD_ERRNO_EMFILE;
    }
    int new_fd = fd_alloc_slot(table);
    if (new_fd < 0) {
        return -ANDROID_BINDER_FD_ERRNO_EMFILE;
    }
    file->ref_count++;
    table->fds[new_fd].in_use = 1;
    table->fds[new_fd].file_index = table->fds[fd].file_index;
    return new_fd;
}

int android_binder_fd_close(android_binder_fd_table_t* table, int fd) {
    if (!fd_slot_valid(table, fd)) {
        return -ANDROID_BINDER_FD_ERRNO_EBADF;
    }
    int file_index = table->fds[fd].file_index;
    android_binder_fd_file_t* file = &table->files[file_index];
    if (file->ref_count == 0U) {
        return -ANDROID_BINDER_FD_ERRNO_EBADF;
    }

    file->ref_count--;
    table->fds[fd].in_use = 0;
    table->fds[fd].file_index = -1;

    if (file->ref_count == 0U) {
        int rc = android_binder_protocol_close(&file->proto);
        if (rc != ANDROID_BINDER_PROTO_OK) {
            /* Restore the descriptor on an unexpected busy collision. */
            file->ref_count = 1U;
            table->fds[fd].in_use = 1;
            table->fds[fd].file_index = file_index;
            return android_binder_fd_to_linux_errno(rc);
        }
        file->in_use = 0;
        file->domain = 0U;
    }
    return 0;
}

int android_binder_fd_ioctl(android_binder_fd_table_t* table, int fd,
                            uint64_t cmd, uint64_t arg) {
    if (!fd_slot_valid(table, fd)) {
        return -ANDROID_BINDER_FD_ERRNO_EBADF;
    }
    android_binder_fd_file_t* file =
        &table->files[table->fds[fd].file_index];
    int rc = android_binder_protocol_ioctl(&file->proto, cmd, arg);
    return android_binder_fd_to_linux_errno(rc);
}

int android_binder_fd_process_exit(android_binder_fd_table_t* table, uint32_t pid) {
    if (!table || pid == 0U) {
        return -ANDROID_BINDER_FD_ERRNO_EINVAL;
    }
    int closed_fds = 0;

    for (uint32_t i = 0; i < ANDROID_BINDER_FD_MAX_DESCRIPTORS; i++) {
        if (!table->fds[i].in_use) {
            continue;
        }
        int file_index = table->fds[i].file_index;
        if (file_index < 0 ||
            (uint32_t)file_index >= ANDROID_BINDER_FD_MAX_OPEN_FILES) {
            continue;
        }
        android_binder_fd_file_t* file = &table->files[file_index];
        if (!file->in_use || !android_binder_protocol_is_active(&file->proto)) {
            continue;
        }
        if (file->proto.caller_pid != pid) {
            continue;
        }
        if (file->ref_count > 0U) {
            file->ref_count--;
        }
        table->fds[i].in_use = 0;
        table->fds[i].file_index = -1;
        closed_fds++;
    }

    for (uint32_t i = 0; i < ANDROID_BINDER_FD_MAX_OPEN_FILES; i++) {
        android_binder_fd_file_t* file = &table->files[i];
        if (!file->in_use || file->ref_count != 0U) {
            continue;
        }
        int rc = android_binder_protocol_process_exit(&file->proto);
        if (rc == ANDROID_BINDER_PROTO_OK ||
            rc == ANDROID_BINDER_PROTO_ERR_STALE_CONTEXT) {
            file->in_use = 0;
            file->domain = 0U;
        }
    }
    return closed_fds;
}

int android_binder_fd_release_all(android_binder_fd_table_t* table) {
    if (!table) {
        return -ANDROID_BINDER_FD_ERRNO_EINVAL;
    }
    int rc_out = 0;
    for (uint32_t i = 0; i < ANDROID_BINDER_FD_MAX_OPEN_FILES; i++) {
        android_binder_fd_file_t* file = &table->files[i];
        if (!file->in_use) {
            continue;
        }
        int rc = android_binder_protocol_close(&file->proto);
        if (rc != ANDROID_BINDER_PROTO_OK &&
            rc != ANDROID_BINDER_PROTO_ERR_STALE_CONTEXT) {
            rc_out = android_binder_fd_to_linux_errno(rc);
        }
        file->in_use = 0;
        file->ref_count = 0U;
        file->domain = 0U;
    }
    for (uint32_t i = 0; i < ANDROID_BINDER_FD_MAX_DESCRIPTORS; i++) {
        table->fds[i].in_use = 0;
        table->fds[i].file_index = -1;
    }
    return rc_out;
}

uint32_t android_binder_fd_ref_count(const android_binder_fd_table_t* table, int fd) {
    if (!fd_slot_valid(table, fd)) {
        return 0U;
    }
    return table->files[table->fds[fd].file_index].ref_count;
}

android_binder_protocol_t* android_binder_fd_context(android_binder_fd_table_t* table,
                                                     int fd) {
    if (!fd_slot_valid(table, fd)) {
        return NULL;
    }
    return &table->files[table->fds[fd].file_index].proto;
}
