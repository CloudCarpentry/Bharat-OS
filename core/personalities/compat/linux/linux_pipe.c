/* SPDX-License-Identifier: MIT */
#include "linux_pipe.h"
#include "linux_errno.h"
#include "linux_wait.h"
#include "slab.h"
#include "syscall/usercopy.h"

#define MAX_LINUX_PIPES 64
#define COPY_AT_ONCE 4096U /* copies from and to programs are not longer */

static linux_pipe_t g_linux_pipe_pool[MAX_LINUX_PIPES];

linux_pipe_t *linux_pipe_alloc(void) {
    for (int i = 0; i < MAX_LINUX_PIPES; i++) {
        linux_pipe_t *pipe = &g_linux_pipe_pool[i];
        if (!linux_object_claim(&pipe->in_use)) continue;
        pipe->buffer = kmalloc(LINUX_PIPE_BUF_SIZE);
        if (!pipe->buffer) {
            linux_object_release(&pipe->in_use);
            return NULL;
        }
        pipe->head = pipe->tail = pipe->count = 0U;
        pipe->readers = pipe->writers = 1U;
        ++pipe->age;
        return pipe;
    }
    return NULL;
}

void linux_pipe_open_read(linux_pipe_t *pipe) { ++pipe->readers; }
void linux_pipe_open_write(linux_pipe_t *pipe) { ++pipe->writers; }

static void close_end(linux_pipe_t *pipe, uint32_t *end) {
    if (--*end == 0U) (void)wait_source_notify(&pipe->changed);
    if (pipe->readers != 0U || pipe->writers != 0U) return;
    kfree(pipe->buffer);
    pipe->buffer = NULL;
    linux_object_release(&pipe->in_use);
}

void linux_pipe_close_read(linux_pipe_t *pipe) { close_end(pipe, &pipe->readers); }
void linux_pipe_close_write(linux_pipe_t *pipe) { close_end(pipe, &pipe->writers); }

bool linux_pipe_has_reader(const linux_pipe_t *pipe) { return pipe->readers != 0U; }
bool linux_pipe_has_writer(const linux_pipe_t *pipe) { return pipe->writers != 0U; }

/* An end that nobody can fill or empty any more does not wait either */
bool linux_pipe_is_readable(const linux_pipe_t *pipe) {
    return pipe->count > 0U || !linux_pipe_has_writer(pipe);
}

bool linux_pipe_is_writable(const linux_pipe_t *pipe) {
    return LINUX_PIPE_BUF_SIZE - pipe->count >= LINUX_PIPE_ATOMIC || !linux_pipe_has_reader(pipe);
}

/* 0, or the error: all files of the pipe were closed meanwhile, or a signal waits */
static long wait_for_change(linux_pipe_t *pipe) {
    const uint32_t age = pipe->age;
    const bool interrupted = !linux_wait_for(&pipe->changed, WAIT_NO_END);
    if (!pipe->buffer || pipe->age != age) return -LINUX_EBADF;
    return interrupted ? -LINUX_EINTR : 0;
}

long linux_pipe_read(linux_pipe_t *pipe, void *buf, size_t count, bool nonblock) {
    if (!pipe || !buf) return -LINUX_EFAULT;
    if (count == 0U) return 0;

    while (!linux_pipe_is_readable(pipe)) {
        if (nonblock) return -LINUX_EAGAIN;
        const long ended = wait_for_change(pipe);
        /* What came at the same time is not left for later */
        if (ended != 0 && (ended != -LINUX_EINTR || !linux_pipe_is_readable(pipe))) return ended;
    }

    const bool writers_wait = LINUX_PIPE_BUF_SIZE - pipe->count < LINUX_PIPE_ATOMIC;
    size_t copied = 0U;
    long failed = 0;
    while (copied < count && pipe->count != 0U) {
        size_t chunk = count - copied;
        if (chunk > pipe->count) chunk = pipe->count;
        if (chunk > COPY_AT_ONCE) chunk = COPY_AT_ONCE;
        if (chunk > LINUX_PIPE_BUF_SIZE - pipe->head) chunk = LINUX_PIPE_BUF_SIZE - pipe->head;
        if (bh_copy_to_user((uint8_t *)buf + copied, pipe->buffer + pipe->head, chunk) != BH_OK) {
            failed = -LINUX_EFAULT;
            break;
        }
        pipe->head = (pipe->head + chunk) % LINUX_PIPE_BUF_SIZE;
        pipe->count -= chunk;
        copied += chunk;
    }
    if (copied == 0U) return failed;
    if (writers_wait) (void)wait_source_notify(&pipe->changed);
    return (long)copied;
}

long linux_pipe_write(linux_pipe_t *pipe, const void *buf, size_t count, bool nonblock) {
    if (!pipe || !buf) return -LINUX_EFAULT;
    if (count == 0U) return 0;

    const size_t needed = count <= LINUX_PIPE_ATOMIC ? count : 1U;
    size_t written = 0U;
    long failed = 0;
    while (written < count) {
        if (!linux_pipe_has_reader(pipe)) {
            failed = -LINUX_EPIPE;
            break;
        }
        const size_t room = LINUX_PIPE_BUF_SIZE - pipe->count;
        /* A small write that has begun has room for all of it */
        if (written == 0U ? room < needed : room == 0U) {
            if (nonblock) {
                failed = -LINUX_EAGAIN;
                break;
            }
            failed = wait_for_change(pipe);
            if (failed != 0) break;
            continue;
        }
        size_t chunk = count - written;
        if (chunk > room) chunk = room;
        if (chunk > COPY_AT_ONCE) chunk = COPY_AT_ONCE;
        if (chunk > LINUX_PIPE_BUF_SIZE - pipe->tail) chunk = LINUX_PIPE_BUF_SIZE - pipe->tail;
        if (bh_copy_from_user(pipe->buffer + pipe->tail, (const uint8_t *)buf + written,
                              chunk) != BH_OK) {
            failed = -LINUX_EFAULT;
            break;
        }
        const bool was_empty = pipe->count == 0U;
        pipe->tail = (pipe->tail + chunk) % LINUX_PIPE_BUF_SIZE;
        pipe->count += chunk;
        written += chunk;
        if (was_empty) (void)wait_source_notify(&pipe->changed);
    }
    return written != 0U ? (long)written : failed;
}
