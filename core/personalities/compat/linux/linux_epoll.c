/* SPDX-License-Identifier: MIT */
#include "linux_epoll.h"
#include "linux_compat.h"
#include "linux_errno.h"
#include "linux_wait.h"
#include "time/ktime.h"

#define MAX_LINUX_EPOLLS 64

static linux_epoll_t g_linux_epoll_pool[MAX_LINUX_EPOLLS];

linux_epoll_t *linux_epoll_alloc(int flags) {
    (void)flags;
    for (int i = 0; i < MAX_LINUX_EPOLLS; i++) {
        linux_epoll_t *ep = &g_linux_epoll_pool[i];
        if (!linux_object_claim(&ep->in_use)) continue;
        ep->count = 0U;
        ep->ref_count = 1;
        ++ep->age;
        return ep;
    }
    return NULL;
}

void linux_epoll_ref(linux_epoll_t *ep) {
    if (ep) {
        ep->ref_count++;
    }
}

void linux_epoll_unref(linux_epoll_t *ep) {
    if (!ep) return;
    ep->ref_count--;
    if (ep->ref_count <= 0) {
        (void)wait_source_notify(&ep->changed);
        linux_object_release(&ep->in_use);
    }
}

long linux_epoll_ctl(linux_epoll_t *ep, int op, int fd, const struct linux_epoll_event *event) {
    if (!ep || fd < 0 || fd >= LINUX_MAX_FDS) return -LINUX_EBADF;

    if (op == LINUX_EPOLL_CTL_ADD) {
        if (!event) return -LINUX_EFAULT;
        for (size_t i = 0; i < ep->count; i++) {
            if (ep->watches[i].active && ep->watches[i].fd == fd) {
                return -LINUX_EEXIST;
            }
        }
        size_t idx = 0U;
        while (idx < ep->count && ep->watches[idx].active) idx++;
        if (idx >= LINUX_EPOLL_MAX_WATCH) {
            return -LINUX_ENOSPC;
        }
        if (idx == ep->count) ep->count++;
        ep->watches[idx].fd = fd;
        ep->watches[idx].event = *event;
        ep->watches[idx].active = true;
        (void)wait_source_notify(&ep->changed);
        return 0;
    } else if (op == LINUX_EPOLL_CTL_MOD) {
        if (!event) return -LINUX_EFAULT;
        for (size_t i = 0; i < ep->count; i++) {
            if (ep->watches[i].active && ep->watches[i].fd == fd) {
                ep->watches[i].event = *event;
                (void)wait_source_notify(&ep->changed);
                return 0;
            }
        }
        return -LINUX_ENOENT;
    } else if (op == LINUX_EPOLL_CTL_DEL) {
        for (size_t i = 0; i < ep->count; i++) {
            if (ep->watches[i].active && ep->watches[i].fd == fd) {
                ep->watches[i].active = false;
                return 0;
            }
        }
        return -LINUX_ENOENT;
    }

    return -LINUX_EINVAL;
}

/* Which files are ready. With a set, also waits for the others. */
static int epoll_look(const linux_epoll_t *ep, const linux_process_state_t *st,
                      struct linux_epoll_event *events, int maxevents, wait_set_t *set,
                      uint64_t *until_ns) {
    int ready = 0;
    for (size_t i = 0; i < ep->count && ready < maxevents; i++) {
        const linux_epoll_watch_t *watch = &ep->watches[i];
        if (!watch->active) continue;
        const linux_fd_map_t *file = &st->fd_table[watch->fd];
        if (set) linux_file_wait(file, watch->event.events, set, until_ns);
        const uint32_t matched =
            linux_file_ready(file) & (watch->event.events | LINUX_EPOLLERR | LINUX_EPOLLHUP);
        if (matched != 0U) {
            events[ready].events = matched;
            events[ready].data = watch->event.data;
            ready++;
        }
    }
    return ready;
}

long linux_epoll_wait(linux_epoll_t *ep, linux_process_state_t *st, struct linux_epoll_event *events, int maxevents, int timeout_ms) {
    if (!ep || !st || !events || maxevents <= 0) return -LINUX_EINVAL;

    const uint32_t age = ep->age;
    const uint64_t end = timeout_ms < 0 ? WAIT_NO_END
                                        : bh_ktime_now() + (uint64_t)timeout_ms * 1000000ULL;
    for (;;) {
        int ready = epoll_look(ep, st, events, maxevents, NULL, NULL);
        if (ready > 0 || timeout_ms == 0 || (timeout_ms > 0 && bh_ktime_now() >= end)) return ready;

        wait_entry_t entries[LINUX_EPOLL_MAX_WATCH + 1U];
        wait_set_t set;
        uint64_t until = end;
        wait_set_begin(&set, entries, LINUX_EPOLL_MAX_WATCH + 1U);
        (void)wait_set_add(&set, &ep->changed); /* another thread may add a file */
        ready = epoll_look(ep, st, events, maxevents, &set, &until);
        if (ready > 0) {
            wait_set_cancel(&set);
            return ready;
        }
        const bool interrupted =
            wait_set_finish(&set, until) == K_ERR_INTERRUPTED && linux_signal_waits();
        if (ep->ref_count <= 0 || ep->age != age) return -LINUX_EBADF;
        if (interrupted) {
            ready = epoll_look(ep, st, events, maxevents, NULL, NULL);
            return ready > 0 ? ready : -LINUX_EINTR;
        }
    }
}
