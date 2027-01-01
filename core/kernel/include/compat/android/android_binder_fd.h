#ifndef BHARAT_ANDROID_BINDER_FD_H
#define BHARAT_ANDROID_BINDER_FD_H

#include "compat/android/android_binder_protocol.h"

/*
 * Host-testable Binder open/close/IOCTL lifecycle adapter (BH-ANDROID-P1-007C).
 *
 * This adapter models the per-open context association, descriptor reference
 * counting and final-close cleanup that a future Linux personality fd-table
 * integration needs. It is NOT wired into the native Linux syscall boundary.
 *
 * Trusted identity: the caller passes android_binder_protocol_config_t from a
 * trusted adapter. Wire identity fields are never used. A generic host caller
 * supplying PID/UID/SID is a fixture, not authenticated production identity.
 *
 * Adapter operations are single-owner serialized. The protocol try-lock still
 * protects each protocol call and reports BUSY on a collision.
 */

#define ANDROID_BINDER_FD_MAX_DESCRIPTORS 16U
#define ANDROID_BINDER_FD_MAX_OPEN_FILES   8U
#define ANDROID_BINDER_FD_MAX_REFERENCES   8U

/* Linux generic errno values used by the explicit translation table. */
#define ANDROID_BINDER_FD_ERRNO_EPERM     1
#define ANDROID_BINDER_FD_ERRNO_ENOENT    2
#define ANDROID_BINDER_FD_ERRNO_EIO       5
#define ANDROID_BINDER_FD_ERRNO_EBADF     9
#define ANDROID_BINDER_FD_ERRNO_EAGAIN   11
#define ANDROID_BINDER_FD_ERRNO_ENOMEM   12
#define ANDROID_BINDER_FD_ERRNO_EACCES   13
#define ANDROID_BINDER_FD_ERRNO_EFAULT   14
#define ANDROID_BINDER_FD_ERRNO_EBUSY    16
#define ANDROID_BINDER_FD_ERRNO_EINVAL   22
#define ANDROID_BINDER_FD_ERRNO_EMFILE   24
#define ANDROID_BINDER_FD_ERRNO_ENOSYS   38
#define ANDROID_BINDER_FD_ERRNO_ESTALE  116

typedef struct {
    int in_use;
    uint32_t domain;
    uint32_t ref_count;
    uint32_t open_id;
    android_binder_protocol_t proto;
} android_binder_fd_file_t;

typedef struct {
    int in_use;
    int file_index;
} android_binder_fd_slot_t;

typedef struct {
    android_binder_fd_slot_t fds[ANDROID_BINDER_FD_MAX_DESCRIPTORS];
    android_binder_fd_file_t files[ANDROID_BINDER_FD_MAX_OPEN_FILES];
    uint32_t next_open_id;
} android_binder_fd_table_t;

/**
 * @brief Initialize an empty bounded descriptor adapter table.
 */
void android_binder_fd_table_init(android_binder_fd_table_t* table);

/**
 * @brief Translate a protocol error code to a negative Linux errno (0 on OK).
 */
int android_binder_fd_to_linux_errno(int proto_rc);

/**
 * @brief Map a Binder device path to a Binder domain.
 * Returns the domain or 0xFFFFFFFFU when the path is not supported.
 */
uint32_t android_binder_fd_domain_from_path(const char* path);

/**
 * @brief Open one Binder device and create its associated protocol context.
 * Returns a non-negative fd number or a negative Linux errno.
 */
int android_binder_fd_open(android_binder_fd_table_t* table,
                           const char* device_path,
                           const android_binder_protocol_config_t* cfg);

/**
 * @brief Duplicate a Binder fd. Duplicated fds share one open context.
 */
int android_binder_fd_dup(android_binder_fd_table_t* table, int fd);

/**
 * @brief Close a Binder fd. Final close destroys the protocol context.
 */
int android_binder_fd_close(android_binder_fd_table_t* table, int fd);

/**
 * @brief Dispatch a Binder ioctl through an open fd.
 * Returns 0 or a negative Linux errno.
 */
int android_binder_fd_ioctl(android_binder_fd_table_t* table, int fd,
                            uint64_t cmd, uint64_t arg);

/**
 * @brief Close all Binder descriptors for one trusted fixture PID.
 * Returns the number of descriptors closed, or a negative Linux errno.
 */
int android_binder_fd_process_exit(android_binder_fd_table_t* table, uint32_t pid);

/**
 * @brief Close every open Binder file and clear the table.
 */
int android_binder_fd_release_all(android_binder_fd_table_t* table);

/**
 * @brief Return the reference count of the open file behind fd, or 0.
 */
uint32_t android_binder_fd_ref_count(const android_binder_fd_table_t* table, int fd);

/**
 * @brief Return the open file's protocol context for trusted adapter setup.
 */
android_binder_protocol_t* android_binder_fd_context(android_binder_fd_table_t* table,
                                                     int fd);

#endif /* BHARAT_ANDROID_BINDER_FD_H */
