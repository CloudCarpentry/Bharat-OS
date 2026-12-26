#include "linux_compat.h"
#include "linux_epoll.h"
#include "linux_eventfd.h"
#include "linux_pipe.h"
#include "linux_procfs.h"
#include "linux_timerfd.h"

#include "lib/base/string.h"
#include "sched/sched.h"
#include "slab.h"

/* The system calls of a program run on its home CPU, which also ends it, so what is kept
 * for the program needs no lock. */
linux_process_state_t *linux_get_or_create_process_state(struct bh_process *proc) {
    if (!proc) return NULL;
    if (proc->personality_data) return proc->personality_data;

    linux_process_state_t *st = kmalloc(sizeof(*st));
    if (!st) return NULL;
    memset(st, 0, sizeof(*st));
    for (int fd = 0; fd <= 2; ++fd) {
        st->fd_table[fd].type = LINUX_FD_TYPE_CONSOLE;
        st->fd_table[fd].linux_fd = fd;
        st->fd_table[fd].ref_count = 1;
    }
    st->next_fd = 3;
    st->cwd[0] = '/';
    proc->personality_data = st;
    return st;
}

static void drop_file(linux_fd_map_t *file) {
    switch (file->type) {
    case LINUX_FD_TYPE_PIPE_READ: linux_pipe_close_read(file->priv_data); break;
    case LINUX_FD_TYPE_PIPE_WRITE: linux_pipe_close_write(file->priv_data); break;
    case LINUX_FD_TYPE_EVENTFD: linux_eventfd_unref(file->priv_data); break;
    case LINUX_FD_TYPE_TIMERFD: linux_timerfd_unref(file->priv_data); break;
    case LINUX_FD_TYPE_EPOLL: linux_epoll_unref(file->priv_data); break;
    case LINUX_FD_TYPE_PROC: linux_procfs_file_unref(file->priv_data); break;
    default: break;
    }
}

void linux_destroy_process_state(struct bh_process *proc) {
    if (!proc || !proc->personality_data) return;
    linux_process_state_t *st = proc->personality_data;
    proc->personality_data = NULL;
    for (int fd = 0; fd < LINUX_MAX_FDS; ++fd) drop_file(&st->fd_table[fd]);
    kfree(st);
}
