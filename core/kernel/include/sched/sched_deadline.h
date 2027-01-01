#ifndef BHARAT_SCHED_DEADLINE_H
#define BHARAT_SCHED_DEADLINE_H

#include <stdbool.h>
#include <stdint.h>
#include "bharat_config.h" /* the profile. All files must see the same one. */
#include "list.h"
/* Include sched/sched.h, which has the tree of the kernel (lib/rbtree) and then this file. */

/*
 * What a CPU has to do at a time, the earliest first (ADR-060). Each CPU has one queue and is the
 * only one that touches it, so there is no lock. Others send a request.
 *
 * An entry is part of what waits, for example of a thread, so that a queue cannot be full.
 * Entries with the same time come out in the order in which they were added.
 *
 * Small kernels have an ordered list, others a balanced tree. Looking at the first entry costs the
 * same few steps in both, however many there are.
 */
#if !defined(SCHED_DEADLINE_LIST)
#if defined(BHARAT_PROFILE_MPU_ONLY) || defined(BHARAT_PROFILE_MMU_LITE)
#define SCHED_DEADLINE_LIST 1
#else
#define SCHED_DEADLINE_LIST 0
#endif
#endif

typedef struct {
    uint64_t when; /* do not change it while the entry is in a queue */
#if SCHED_DEADLINE_LIST
    list_head_t node;
#else
    struct rb_node node;
#endif
} sched_deadline_t;

typedef struct {
#if SCHED_DEADLINE_LIST
    list_head_t entries;
#else
    struct rb_root entries;
    sched_deadline_t *first;
#endif
} sched_deadline_queue_t;

void sched_deadline_queue_init(sched_deadline_queue_t *queue);
void sched_deadline_add(sched_deadline_queue_t *queue, sched_deadline_t *entry);
/* The entry must be in this queue. */
void sched_deadline_remove(sched_deadline_queue_t *queue, sched_deadline_t *entry);

/* The earliest entry, or NULL */
static inline sched_deadline_t *sched_deadline_first(const sched_deadline_queue_t *queue) {
#if SCHED_DEADLINE_LIST
    return list_empty(&queue->entries) ? NULL
                                       : list_entry(queue->entries.next, sched_deadline_t, node);
#else
    return queue->first;
#endif
}

#endif
