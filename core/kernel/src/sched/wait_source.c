#include "sched/wait_source.h"

#include <stddef.h>

#include "sched/sched.h"
#include "time/ktime.h"

static void source_lock(wait_source_t *source) {
    spin_lock(&source->lock);
    if (!source->entries.next) list_init(&source->entries);
}

static void entry_unlink(wait_entry_t *entry) {
    list_del(&entry->link);
    --entry->source->count;
    __atomic_store_n(&entry->linked, false, __ATOMIC_RELEASE);
}

static void entries_remove(wait_set_t *set) {
    for (uint32_t i = 0U; i < set->count; ++i) {
        wait_entry_t *entry = &set->entries[i];
        if (!__atomic_load_n(&entry->linked, __ATOMIC_ACQUIRE)) continue;
        source_lock(entry->source);
        if (entry->linked) entry_unlink(entry);
        spin_unlock(&entry->source->lock);
    }
    set->count = 0U;
}

void wait_set_begin(wait_set_t *set, wait_entry_t *entries, uint32_t room) {
    bh_thread_t *thread = sched_current_thread();
    set->entries = entries;
    set->count = 0U;
    set->room = room;
    thread->wait_set = set;
    /* The thread sleeps on its own id, and the entries say whom to wake */
    thread_wait_begin(THREAD_WAIT_SOURCE, thread->thread_id, UINT32_MAX);
}

kstatus_t wait_set_add(wait_set_t *set, wait_source_t *source) {
    if (set->count == set->room) return K_ERR_NO_RESOURCES;
    wait_entry_t *entry = &set->entries[set->count];
    entry->source = source;
    entry->thread_id = sched_current_thread()->thread_id;
    source_lock(source);
    list_add_tail(&entry->link, &source->entries);
    ++source->count;
    entry->linked = true;
    spin_unlock(&source->lock);
    ++set->count;
    return K_OK;
}

static void set_end(wait_set_t *set) {
    entries_remove(set);
    sched_current_thread()->wait_set = NULL;
}

kstatus_t wait_set_finish(wait_set_t *set, uint64_t until_ns) {
    uint64_t ticks = THREAD_WAIT_FOREVER;
    if (until_ns != WAIT_NO_END) {
        const uint64_t now = bh_ktime_now();
        ticks = until_ns > now ? sched_ticks_for_ns(until_ns - now) : 0U;
    }
    const kstatus_t status = thread_wait_finish(ticks);
    set_end(set);
    return status;
}

void wait_set_cancel(wait_set_t *set) {
    (void)thread_wait_cancel();
    set_end(set);
}

uint32_t wait_source_notify(wait_source_t *source) {
    uint32_t notified = 0U;
    uint32_t left;
    source_lock(source);
    /* Not those that come back meanwhile, which are behind the others */
    left = source->count;
    while (left-- != 0U && !list_empty(&source->entries)) {
        wait_entry_t *entry = (wait_entry_t *)(uintptr_t)((uintptr_t)source->entries.next -
                                                          offsetof(wait_entry_t, link));
        const uint64_t thread_id = entry->thread_id;
        entry_unlink(entry);
        /* From here on the entry may be gone. Waking may take a while, so not under the lock. */
        spin_unlock(&source->lock);
        (void)thread_wake(NULL, THREAD_WAIT_SOURCE, thread_id, UINT32_MAX, 1U);
        ++notified;
        source_lock(source);
    }
    spin_unlock(&source->lock);
    return notified;
}

void wait_set_forget(bh_thread_t *thread) {
    if (!thread->wait_set) return;
    entries_remove(thread->wait_set);
    thread->wait_set = NULL;
}
