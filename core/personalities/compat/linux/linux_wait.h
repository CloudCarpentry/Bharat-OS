/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_LINUX_WAIT_H
#define BHARAT_LINUX_WAIT_H

#include <stdbool.h>
#include <stdint.h>

#include "linux_compat.h"
#include "sched/wait_source.h"

/*
 * What Linux files have in common for waiting. The system calls on a file run on the CPU that
 * owns it, the home of the programs that share it, and the kernel does not switch threads by
 * itself. So nothing changes between a look at a file and what a call then does with it.
 *
 * While a thread waits, another one may close the file, and the place may even be used again.
 * Its age tells.
 */

/* Waits for one source, whose object is not ready now. False if a signal ended the wait. */
bool linux_wait_for(wait_source_t *source, uint64_t until_ns);

/* The tables of objects belong to all programs, on all CPUs. Takes a free place in one. */
bool linux_object_claim(int *in_use);
void linux_object_release(int *in_use);

/* What poll() and epoll report about a file. Both have the same bits for it. */
uint32_t linux_file_ready(const linux_fd_map_t *file);
/* Adds the source of the file, if it can change, and lowers *until_ns to the time at which it
 * gets ready for one of the events by itself */
void linux_file_wait(const linux_fd_map_t *file, uint32_t events, wait_set_t *set,
                     uint64_t *until_ns);

#endif /* BHARAT_LINUX_WAIT_H */
