#include "sched/sched.h"

#if SCHED_DEADLINE_LIST

void sched_deadline_queue_init(sched_deadline_queue_t *queue) {
    list_init(&queue->entries);
}

/* From the end, because most new times are later than those that wait already */
void sched_deadline_add(sched_deadline_queue_t *queue, sched_deadline_t *entry) {
    list_head_t *before = queue->entries.prev;
    while (before != &queue->entries &&
           list_entry(before, sched_deadline_t, node)->when > entry->when) {
        before = before->prev;
    }
    list_add(&entry->node, before);
}

void sched_deadline_remove(sched_deadline_queue_t *queue, sched_deadline_t *entry) {
    (void)queue;
    list_del(&entry->node);
}

#else

void sched_deadline_queue_init(sched_deadline_queue_t *queue) {
    queue->entries = RB_ROOT;
    queue->first = NULL;
}

void sched_deadline_add(sched_deadline_queue_t *queue, sched_deadline_t *entry) {
    struct rb_node **link = &queue->entries.rb_node;
    struct rb_node *parent = NULL;
    bool is_first = true;
    while (*link) {
        parent = *link;
        if (entry->when < list_entry(parent, sched_deadline_t, node)->when) {
            link = &parent->rb_left;
        } else {
            link = &parent->rb_right;
            is_first = false;
        }
    }
    rb_link_node(&entry->node, parent, link);
    rb_insert_color(&entry->node, &queue->entries);
    if (is_first) {
        queue->first = entry;
    }
}

void sched_deadline_remove(sched_deadline_queue_t *queue, sched_deadline_t *entry) {
    if (queue->first == entry) {
        struct rb_node *next = rb_next(&entry->node);
        queue->first = next ? list_entry(next, sched_deadline_t, node) : NULL;
    }
    rb_erase(&entry->node, &queue->entries);
}

#endif
