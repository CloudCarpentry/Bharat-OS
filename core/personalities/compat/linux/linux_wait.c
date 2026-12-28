/* SPDX-License-Identifier: MIT */
#include "linux_wait.h"

#include "linux_epoll.h"
#include "linux_eventfd.h"
#include "linux_pipe.h"
#include "linux_timerfd.h"

bool linux_wait_for(wait_source_t *source, uint64_t until_ns) {
    wait_entry_t entry;
    wait_set_t set;
    wait_set_begin(&set, &entry, 1U);
    (void)wait_set_add(&set, source);
    return wait_set_finish(&set, until_ns) != K_ERR_INTERRUPTED || !linux_signal_waits();
}

bool linux_object_claim(int *in_use) {
    int unused = 0;
    return __atomic_compare_exchange_n(in_use, &unused, 1, false, __ATOMIC_ACQUIRE,
                                       __ATOMIC_RELAXED);
}

void linux_object_release(int *in_use) {
    __atomic_store_n(in_use, 0, __ATOMIC_RELEASE);
}

uint32_t linux_file_ready(const linux_fd_map_t *file) {
    void *const object = file->priv_data;
    switch (file->type) {
    case LINUX_FD_TYPE_NONE: return 0U;
    case LINUX_FD_TYPE_CONSOLE: return LINUX_EPOLLOUT;
    case LINUX_FD_TYPE_PIPE_READ:
        return (linux_pipe_is_readable(object) ? LINUX_EPOLLIN : 0U) |
               (linux_pipe_has_writer(object) ? 0U : LINUX_EPOLLHUP);
    case LINUX_FD_TYPE_PIPE_WRITE:
        return (linux_pipe_is_writable(object) ? LINUX_EPOLLOUT : 0U) |
               (linux_pipe_has_reader(object) ? 0U : LINUX_EPOLLERR);
    case LINUX_FD_TYPE_EVENTFD:
        return (linux_eventfd_is_readable(object) ? LINUX_EPOLLIN : 0U) |
               (linux_eventfd_is_writable(object) ? LINUX_EPOLLOUT : 0U);
    case LINUX_FD_TYPE_TIMERFD: return linux_timerfd_is_readable(object) ? LINUX_EPOLLIN : 0U;
    default: return LINUX_EPOLLIN | LINUX_EPOLLOUT;
    }
}

void linux_file_wait(const linux_fd_map_t *file, uint32_t events, wait_set_t *set,
                     uint64_t *until_ns) {
    wait_source_t *source;
    switch (file->type) {
    case LINUX_FD_TYPE_TIMERFD: {
        linux_timerfd_t *timer = file->priv_data;
        if ((events & LINUX_EPOLLIN) != 0U && timer->expiry_ns != 0U &&
            timer->expiry_ns < *until_ns)
            *until_ns = timer->expiry_ns;
        source = &timer->changed;
        break;
    }
    case LINUX_FD_TYPE_PIPE_READ:
    case LINUX_FD_TYPE_PIPE_WRITE: source = &((linux_pipe_t *)file->priv_data)->changed; break;
    case LINUX_FD_TYPE_EVENTFD: source = &((linux_eventfd_t *)file->priv_data)->changed; break;
    default: return;
    }
    (void)wait_set_add(set, source); /* the callers have room for all */
}
