/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_LINUX_COMPAT_H
#define BHARAT_LINUX_COMPAT_H

#include <stdint.h>
#include "sched/sched.h"
#include "sched/wait_source.h"
#include "subsys.h"
#include "linux_signal.h"

#define LINUX_MAX_FDS 256

typedef enum {
    LINUX_FD_TYPE_NONE = 0,
    LINUX_FD_TYPE_CONSOLE,
    LINUX_FD_TYPE_FILE,
    LINUX_FD_TYPE_PIPE,
    LINUX_FD_TYPE_PIPE_READ,
    LINUX_FD_TYPE_PIPE_WRITE,
    LINUX_FD_TYPE_EVENTFD,
    LINUX_FD_TYPE_TIMERFD,
    LINUX_FD_TYPE_EPOLL,
    LINUX_FD_TYPE_PROC,
    LINUX_FD_TYPE_SOCKET,
    LINUX_FD_TYPE_DEV_NULL,
    LINUX_FD_TYPE_DEV_ZERO,
    LINUX_FD_TYPE_DEV_URANDOM,
    LINUX_FD_TYPE_DEV_BINDER,
    LINUX_FD_TYPE_DEV_ASHMEM
} linux_fd_type_t;

typedef struct {
    linux_fd_type_t type;
    int linux_fd;
    uint32_t backing_capability;
    uint32_t open_flags;
    uint64_t file_offset;
    int ref_count;
    void *priv_data;
} linux_fd_map_t;

struct bh_process;
struct linux_offers;

typedef struct linux_process_state {
    linux_fd_map_t fd_table[LINUX_MAX_FDS];
    int next_fd;
    char cwd[256];
    uint64_t parent_id;     /* process_id of the Linux program that waits for this one, or 0 */
    uint64_t first_id;      /* of the program that the launcher started; see linux_family.h */
    wait_source_t children; /* one was made, ended or taken away */
    struct linux_offers *offers; /* what execve() can start, see linux_exec.h, or NULL */
    linux_signals_t signals;
    int32_t group;     /* numbers, see linux_group.h */
    int32_t session;
    bool has_replaced; /* execve() has worked, so its parent leaves its group alone */
    uint8_t copy_strategy; /* these two: see linux_copy.h */
    uint8_t copy_choices;
    sched_usage_t children_usage; /* of those that it waited for, and of theirs */
} linux_process_state_t;

linux_process_state_t *linux_get_or_create_process_state(struct bh_process *proc);
void linux_destroy_process_state(struct bh_process *proc);
/* The program has no thread any more: closes its files, whose other ends may wait for that */
void linux_program_ended(struct bh_process *proc);
/* The same open files and directory for a copy of the program, or NULL */
linux_process_state_t *linux_copy_process_state(const linux_process_state_t *from);
/* Another program takes over: closes the files that were opened with O_CLOEXEC */
void linux_close_files_for_exec(linux_process_state_t *st);
/* One more entry of a file table refers to what this one does */
void linux_file_claim(const linux_fd_map_t *file);

int linux_subsys_init(subsys_instance_t* env);
int linux_map_fd_to_capability(subsys_instance_t* env, int linux_fd, uint32_t cap, linux_fd_type_t type);
long linux_syscall_handler(long sysno, long arg1, long arg2, long arg3, long arg4, long arg5, long arg6);

#endif // BHARAT_LINUX_COMPAT_H
