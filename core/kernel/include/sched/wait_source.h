#ifndef BHARAT_SCHED_WAIT_SOURCE_H
#define BHARAT_SCHED_WAIT_SOURCE_H

#include <stdbool.h>
#include <stdint.h>

#include "kernel/status.h"
#include "list.h"
#include "spinlock.h"

/*
 * Waiting for one or more kernel objects, on any CPU and from any program. An object that can be
 * waited for contains a source. Each has its own lock, so that waits for different objects do
 * not meet. The personalities build their files and events on this.
 *
 *   wait_set_begin(&set, entries, room);
 *   wait_set_add(&set, &object->changed);   for each object
 *   look at the objects;
 *   nothing ready: wait_set_finish(&set, until_ns), and look again from the start
 *   else:          wait_set_cancel(&set)
 *
 * A change after wait_set_add() is not missed. A thread may wake without one, so always look
 * again. Whoever changes an object calls wait_source_notify() after the change. Not from
 * interrupts.
 *
 * The memory of a source has to stay valid as long as a thread may wait for it. The set and the
 * entries are on the stack of the waiting thread. If that thread is ended, the kernel takes
 * them out before it frees the stack.
 */
#define WAIT_NO_END UINT64_MAX

typedef struct wait_source {
    spinlock_t lock;
    uint32_t count;
    list_head_t entries; /* zero until the first use */
} wait_source_t;

typedef struct {
    list_head_t link;
    wait_source_t *source;
    uint64_t thread_id;
    bool linked;
} wait_entry_t;

typedef struct wait_set {
    wait_entry_t *entries;
    uint32_t count;
    uint32_t room;
} wait_set_t;

struct bh_thread;

void wait_set_begin(wait_set_t *set, wait_entry_t *entries, uint32_t room);
/* K_ERR_NO_RESOURCES if there is no room for it. The set can still be used then. */
kstatus_t wait_set_add(wait_set_t *set, wait_source_t *source);
/* Sleeps until one of the sources is notified, or until that time on the monotonic clock. K_OK,
 * K_ERR_TIMEOUT, or K_ERR_INTERRUPTED after thread_notify(). Ends the set in all cases. A set
 * without sources is a way to sleep that thread_notify() can end. */
kstatus_t wait_set_finish(wait_set_t *set, uint64_t until_ns);
void wait_set_cancel(wait_set_t *set);
/* Wakes all threads that wait for this source now, and returns how many entries they had */
uint32_t wait_source_notify(wait_source_t *source);
/* For a thread that has ended while it waited */
void wait_set_forget(struct bh_thread *thread);

#endif
