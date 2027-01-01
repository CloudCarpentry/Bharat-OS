#ifndef BHARAT_PROCESS_COPY_H
#define BHARAT_PROCESS_COPY_H

#include <stddef.h>
#include <stdint.h>

#include "arch/user_entry.h"
#include "kernel/status.h"
#include "mm/demand_region.h"
#include "sched/sched.h"

/*
 * A copy of the calling program, for personalities whose programs expect that. Native programs
 * start others explicitly.
 *
 * The copy has the same private memory at the same addresses and one thread, which has the
 * registers of the calling thread. It gets no capability: what else it may use, the
 * personality has to give it. It counts against the limits of the original.
 *
 * Call it on the home CPU of the program, which becomes the home of the copy too. The thread
 * does not run before user_thread_release(). Until then process_copy_discard() takes all back.
 * K_ERR_UNSUPPORTED without address translation, as in MPU builds.
 */
kstatus_t process_copy_current(const trap_frame_t *frame, uintptr_t user_sp,
                               const uintptr_t *thread_pointer, demand_copy_t how,
                               bh_process_t **out);
void process_copy_discard(bh_process_t *copy);

/* Writes into the memory of a copy that does not run yet. The bytes must be in one page. */
kstatus_t process_copy_write(const bh_process_t *copy, uintptr_t address, const void *bytes,
                             size_t size);

#endif
