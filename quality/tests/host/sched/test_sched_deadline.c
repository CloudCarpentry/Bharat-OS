#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "sched/sched.h"

/* Random orders against a model that looks at every entry: the first one is the earliest, and of
 * those with the same time the one that was added first. */
#define ENTRIES 256U

static sched_deadline_t g_entries[ENTRIES];
static uint64_t g_added[ENTRIES]; /* 0: not in the queue, else when it was added */
static uint64_t g_adds;
static uint32_t g_random = 1U;

static uint32_t next_random(void) {
    g_random ^= g_random << 13U;
    g_random ^= g_random >> 17U;
    g_random ^= g_random << 5U;
    return g_random;
}

static sched_deadline_t *model_first(void) {
    sched_deadline_t *first = NULL;
    uint64_t added = 0U;
    for (uint32_t i = 0U; i < ENTRIES; ++i) {
        if (g_added[i] == 0U) continue;
        if (!first || g_entries[i].when < first->when ||
            (g_entries[i].when == first->when && g_added[i] < added)) {
            first = &g_entries[i];
            added = g_added[i];
        }
    }
    return first;
}

static void add(sched_deadline_queue_t *queue, uint32_t i, uint64_t when) {
    g_entries[i].when = when;
    g_added[i] = ++g_adds;
    sched_deadline_add(queue, &g_entries[i]);
}

static void take_out(sched_deadline_queue_t *queue, uint32_t i) {
    sched_deadline_remove(queue, &g_entries[i]);
    memset(&g_entries[i], 0xA5, sizeof(g_entries[i])); /* nothing may lead here any more */
    g_added[i] = 0U;
}

/* spread: how many different times there are. Few of them give many equal ones. */
static void test_random(uint32_t spread) {
    sched_deadline_queue_t queue;
    sched_deadline_queue_init(&queue);
    memset(g_added, 0, sizeof(g_added));
    assert(sched_deadline_first(&queue) == NULL);
    for (uint32_t step = 0U; step < 40000U; ++step) {
        const uint32_t i = next_random() % ENTRIES;
        /* It fills up, and gets empty, by turns */
        const bool fills = (step / 2000U) % 2U == 0U;
        if (g_added[i] == 0U && (fills || next_random() % 4U == 0U)) {
            add(&queue, i, next_random() % spread);
        } else if (g_added[i] != 0U && (!fills || next_random() % 4U == 0U)) {
            take_out(&queue, i);
        }
        assert(sched_deadline_first(&queue) == model_first());
    }
    sched_deadline_t *first;
    while ((first = sched_deadline_first(&queue)) != NULL) {
        assert(first == model_first());
        take_out(&queue, (uint32_t)(first - g_entries));
    }
    assert(model_first() == NULL);
}

/* All places are taken, and the largest times are times like others */
static void test_full_and_far(void) {
    sched_deadline_queue_t queue;
    sched_deadline_queue_init(&queue);
    for (uint32_t i = 0U; i < ENTRIES; ++i) add(&queue, i, UINT64_MAX - i);
    for (uint32_t i = ENTRIES; i-- > 0U;) {
        assert(sched_deadline_first(&queue) == &g_entries[i]);
        take_out(&queue, i);
    }
    assert(sched_deadline_first(&queue) == NULL);
}

int main(void) {
    test_random(4U);
    test_random(300U);
    test_random(UINT32_MAX);
    test_full_and_far();
    printf("deadline queue (%s): PASS\n", SCHED_DEADLINE_LIST ? "list" : "tree");
    return 0;
}
