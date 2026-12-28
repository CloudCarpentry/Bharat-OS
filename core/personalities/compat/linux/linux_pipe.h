/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_LINUX_PIPE_H
#define BHARAT_LINUX_PIPE_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#include "sched/wait_source.h"

/* A write of up to this many bytes is never mixed with others */
#define LINUX_PIPE_ATOMIC 4096U
#define LINUX_PIPE_BUF_SIZE (2U * LINUX_PIPE_ATOMIC)

typedef struct linux_pipe {
    char *buffer;
    size_t head;
    size_t tail;
    size_t count;
    uint32_t readers; /* files that are open for each end */
    uint32_t writers;
    uint32_t age;     /* how often this place was used */
    int in_use;
    wait_source_t changed;
} linux_pipe_t;

/* With one reader and one writer */
linux_pipe_t *linux_pipe_alloc(void);
void linux_pipe_open_read(linux_pipe_t *pipe);
void linux_pipe_open_write(linux_pipe_t *pipe);
void linux_pipe_close_read(linux_pipe_t *pipe);
void linux_pipe_close_write(linux_pipe_t *pipe);

long linux_pipe_read(linux_pipe_t *pipe, void *buf, size_t count, bool nonblock);
long linux_pipe_write(linux_pipe_t *pipe, const void *buf, size_t count, bool nonblock);
bool linux_pipe_has_reader(const linux_pipe_t *pipe);
bool linux_pipe_has_writer(const linux_pipe_t *pipe);
bool linux_pipe_is_readable(const linux_pipe_t *pipe);
bool linux_pipe_is_writable(const linux_pipe_t *pipe);

#endif /* BHARAT_LINUX_PIPE_H */
