#include "linux_compat.h"
#include "linux_epoll.h"
#include "linux_eventfd.h"
#include "linux_family.h"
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
    st->first_id = proc->process_id;
    st->group = st->session = (int32_t)linux_program_number(proc);
    proc->personality_data = st;
    return st;
}

void linux_file_claim(const linux_fd_map_t *file) {
    switch (file->type) {
    case LINUX_FD_TYPE_PIPE_READ: linux_pipe_open_read(file->priv_data); break;
    case LINUX_FD_TYPE_PIPE_WRITE: linux_pipe_open_write(file->priv_data); break;
    case LINUX_FD_TYPE_EVENTFD: linux_eventfd_ref(file->priv_data); break;
    case LINUX_FD_TYPE_TIMERFD: linux_timerfd_ref(file->priv_data); break;
    case LINUX_FD_TYPE_EPOLL: linux_epoll_ref(file->priv_data); break;
    case LINUX_FD_TYPE_PROC: linux_procfs_file_ref(file->priv_data); break;
    default: break;
    }
}

linux_process_state_t *linux_copy_process_state(const linux_process_state_t *from) {
    linux_process_state_t *copy = kmalloc(sizeof(*copy));
    if (!copy) return NULL;
    memset(copy, 0, sizeof(*copy)); /* nobody waits for the copy's children */
    memcpy(copy->fd_table, from->fd_table, sizeof(copy->fd_table));
    memcpy(copy->cwd, from->cwd, sizeof(copy->cwd));
    copy->next_fd = from->next_fd;
    copy->group = from->group;
    copy->session = from->session;
    copy->copy_strategy = from->copy_strategy;
    copy->copy_choices = from->copy_choices;
    linux_signals_copy(&copy->signals, &from->signals);
    for (int fd = 0; fd < LINUX_MAX_FDS; ++fd) linux_file_claim(&copy->fd_table[fd]);
    return copy;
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

static void drop_files(linux_process_state_t *st) {
    for (int fd = 0; fd < LINUX_MAX_FDS; ++fd) {
        linux_fd_map_t file = st->fd_table[fd];
        st->fd_table[fd] = (linux_fd_map_t){0};
        drop_file(&file);
    }
}

void linux_close_files_for_exec(linux_process_state_t *st) {
    for (int fd = 0; fd < LINUX_MAX_FDS; ++fd) {
        linux_fd_map_t file = st->fd_table[fd];
        if (file.type == LINUX_FD_TYPE_NONE || (file.open_flags & LINUX_O_CLOEXEC) == 0U) continue;
        st->fd_table[fd] = (linux_fd_map_t){0};
        drop_file(&file);
    }
}

void linux_program_ended(struct bh_process *proc) {
    if (!proc->personality_data) return;
    drop_files(proc->personality_data);
    linux_family_threads_ended(proc);
}

void linux_destroy_process_state(struct bh_process *proc) {
    if (!proc || !proc->personality_data) return;
    linux_process_state_t *st = proc->personality_data;
    drop_files(st); /* if it never had a thread */
    linux_family_end(proc);
    proc->personality_data = NULL;
    kfree(st->offers); /* the capabilities go with the CSpace */
    kfree(st);
}
