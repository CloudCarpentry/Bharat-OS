/* SPDX-License-Identifier: MIT */
#include "linux_eventfd.h"
#include "linux_errno.h"
#include "linux_wait.h"
#include "syscall/usercopy.h"

#define MAX_LINUX_EVENTFDS 64

static linux_eventfd_t g_linux_eventfd_pool[MAX_LINUX_EVENTFDS];

linux_eventfd_t *linux_eventfd_alloc(unsigned int initval, int flags) {
    for (int i = 0; i < MAX_LINUX_EVENTFDS; i++) {
        linux_eventfd_t *efd = &g_linux_eventfd_pool[i];
        if (!linux_object_claim(&efd->in_use)) continue;
        efd->counter = initval;
        efd->flags = flags;
        efd->ref_count = 1;
        ++efd->age;
        return efd;
    }
    return NULL;
}

void linux_eventfd_ref(linux_eventfd_t *efd) {
    if (efd) {
        efd->ref_count++;
    }
}

void linux_eventfd_unref(linux_eventfd_t *efd) {
    if (!efd) return;
    efd->ref_count--;
    if (efd->ref_count <= 0) {
        (void)wait_source_notify(&efd->changed);
        linux_object_release(&efd->in_use);
    }
}

bool linux_eventfd_is_readable(linux_eventfd_t *efd) {
    if (!efd) return false;
    return efd->counter > 0;
}

bool linux_eventfd_is_writable(linux_eventfd_t *efd) {
    if (!efd) return false;
    return efd->counter < 0xFFFFFFFFFFFFFFFEULL;
}

/* 0, or the error: the last file of it was closed meanwhile, or a signal waits */
static long wait_for_change(linux_eventfd_t *efd) {
    const uint32_t age = efd->age;
    const bool interrupted = !linux_wait_for(&efd->changed, WAIT_NO_END);
    if (efd->ref_count <= 0 || efd->age != age) return -LINUX_EBADF;
    return interrupted ? -LINUX_EINTR : 0;
}

long linux_eventfd_read(linux_eventfd_t *efd, void *buf, size_t count, bool nonblock) {
    if (!efd || !buf) return -LINUX_EFAULT;
    if (count < sizeof(uint64_t)) return -LINUX_EINVAL;

    while (efd->counter == 0) {
        if (nonblock || (efd->flags & LINUX_EFD_NONBLOCK)) {
            return -LINUX_EAGAIN;
        }
        const long ended = wait_for_change(efd);
        if (ended != 0) return ended;
    }

    uint64_t val = 0;
    if (efd->flags & LINUX_EFD_SEMAPHORE) {
        val = 1;
        efd->counter -= 1;
    } else {
        val = efd->counter;
        efd->counter = 0;
    }
    (void)wait_source_notify(&efd->changed);

    bh_status_t s = bh_copy_to_user(buf, &val, sizeof(uint64_t));
    if (s != BH_OK) {
        return -LINUX_EFAULT;
    }

    return (long)sizeof(uint64_t);
}

long linux_eventfd_write(linux_eventfd_t *efd, const void *buf, size_t count, bool nonblock) {
    if (!efd || !buf) return -LINUX_EFAULT;
    if (count < sizeof(uint64_t)) return -LINUX_EINVAL;

    uint64_t val = 0;
    bh_status_t s = bh_copy_from_user(&val, buf, sizeof(uint64_t));
    if (s != BH_OK) {
        return -LINUX_EFAULT;
    }

    if (val == 0xFFFFFFFFFFFFFFFFULL) {
        return -LINUX_EINVAL;
    }

    while (0xFFFFFFFFFFFFFFFEULL - efd->counter < val) {
        if (nonblock || (efd->flags & LINUX_EFD_NONBLOCK)) {
            return -LINUX_EAGAIN;
        }
        const long ended = wait_for_change(efd);
        if (ended != 0) return ended;
    }

    efd->counter += val;
    (void)wait_source_notify(&efd->changed);
    return (long)sizeof(uint64_t);
}
