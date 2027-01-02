#include "cap_internal.h"
#include "mm/rt_pool.h"
#include "sched/sched.h"

/*
 * Working copies of capabilities, for system calls that run away from the home CPU of
 * their program. Only the home CPU may use the program's CSpace. Any other CPU works
 * with a copy, which is a child of the entry in a table of its own. The revoke of the
 * entry therefore ends the copy as it ends any other child on another CPU, before it
 * returns.
 *
 * The program never sees a copy. The index below only says where one may be: the lookup
 * in the table decides, so an index entry that is out of date is a miss.
 */
#define CAP_COPY_SETS 16U
#define CAP_COPY_WAYS 4U

typedef struct {
    uint32_t cspace_id; /* 0 when unused; never used again for another CSpace */
    uint32_t cap_id;
    uint32_t copy_id;
} cap_copy_t;

typedef struct {
    capability_table_t *table;
    cap_copy_t copies[CAP_COPY_SETS][CAP_COPY_WAYS];
    uint32_t oldest[CAP_COPY_SETS];
} cap_copies_t;

static cap_copies_t g_cap_copies[MAX_CPUS]; /* each used by its CPU only */

static uint32_t cap_copy_set(uint32_t cspace_id, uint32_t cap_id) {
    /* The two ends of an endpoint are in slots next to each other */
    return (cspace_id * 5U + bh_cap_index(cap_id)) % CAP_COPY_SETS;
}

/* All programs that run here have their copies in this table, and the number of a copy can come
 * back for the copy of another one. So the entry has to say itself what it is a copy of. */
static bool cap_copy_is_live(const cap_copies_t *here, const cap_copy_t *copy) {
    if (copy->cspace_id == 0U) {
        return false;
    }
    spin_lock(&here->table->lock);
    const capability_entry_t *entry = cap_table_find(here->table, copy->copy_id);
    const bool live = entry != NULL && entry->state == CAP_STATE_LIVE &&
                      bh_cap_generation_matches(entry->generation, bh_cap_generation(copy->copy_id)) &&
                      entry->parent.cspace_id == copy->cspace_id &&
                      entry->parent.slot + 1U == bh_cap_index(copy->cap_id) &&
                      bh_cap_generation_matches(entry->parent.generation,
                                                bh_cap_generation(copy->cap_id));
    spin_unlock(&here->table->lock);
    return live;
}

static const cap_copy_t *cap_copy_find(const cap_copies_t *here, uint32_t cspace_id,
                                       uint32_t cap_id) {
    const cap_copy_t *set = here->copies[cap_copy_set(cspace_id, cap_id)];
    for (uint32_t way = 0U; way < CAP_COPY_WAYS; ++way) {
        if (set[way].cspace_id == cspace_id && set[way].cap_id == cap_id &&
            cap_copy_is_live(here, &set[way])) {
            return &set[way];
        }
    }
    return NULL;
}

/* Returns a place in the index that names no live copy, or NULL if threads wait through all
 * the copies that could make room. */
static cap_copy_t *cap_copy_make_room(cap_copies_t *here, uint32_t set) {
    for (uint32_t way = 0U; way < CAP_COPY_WAYS; ++way) {
        if (!cap_copy_is_live(here, &here->copies[set][way])) {
            return &here->copies[set][way];
        }
    }
    for (uint32_t tries = 0U; tries < CAP_COPY_WAYS; ++tries) {
        cap_copy_t *copy = &here->copies[set][here->oldest[set]++ % CAP_COPY_WAYS];
        if (!thread_waits_through(here->table, copy->copy_id)) {
            /* Never shared onwards, so this asks no other CPU */
            (void)cap_table_revoke(here->table, copy->copy_id);
            return copy;
        }
    }
    return NULL;
}

static const cap_copy_t *cap_copy_fetch(cap_copies_t *here, const capability_table_t *home,
                                        uint32_t cap_id) {
    if (here->table == NULL) {
        rt_pool_setup_begin();
        here->table = cap_table_create();
        rt_pool_setup_end();
    }
    if (here->table == NULL || !bh_cap_is_valid_encoding(cap_id) || bh_cap_index(cap_id) == 0U) {
        return NULL;
    }
    cap_copy_t *copy = cap_copy_make_room(here, cap_copy_set(home->cspace_id, cap_id));
    if (copy == NULL) {
        return NULL;
    }
    copy->cspace_id = 0U;
    bh_cap_locator_t entry = cap_locator_make(home, bh_cap_index(cap_id) - 1U,
                                              bh_cap_generation(cap_id), 0U);
    /* The table and its blocks stay with this CPU, so no program pays for them with the objects
     * that are reserved for it. */
    rt_pool_setup_begin();
    const kstatus_t status = cap_remote_fetch_copy(&entry, here->table, &copy->copy_id);
    rt_pool_setup_end();
    if (status != K_OK) {
        return NULL;
    }
    copy->cap_id = cap_id;
    copy->cspace_id = home->cspace_id;
    return copy;
}

kstatus_t cap_use_here(capability_table_t **table, uint32_t *cap_id) {
    const capability_table_t *home = *table;
    if (home->owner_core == hal_cpu_get_id()) {
        return K_OK;
    }
    cap_copies_t *here = &g_cap_copies[hal_cpu_get_id()];
    const cap_copy_t *copy = cap_copy_find(here, home->cspace_id, *cap_id);
    if (copy == NULL) {
        copy = cap_copy_fetch(here, home, *cap_id);
    }
    if (copy != NULL) {
        *table = here->table;
        *cap_id = copy->copy_id;
        return K_OK;
    }
    /* The home CPU says why not, or does without a copy */
    return cap_go_home(home);
}

kstatus_t cap_go_home(const capability_table_t *home) {
    kstatus_t status = sched_begin_kernel_work();
    if (status != K_OK) {
        return status;
    }
    return home->owner_core == hal_cpu_get_id() ? K_OK : K_ERR_CAP_OWNERSHIP;
}

bool cap_table_has_copies(const capability_table_t *table) {
    return table != NULL && table == g_cap_copies[hal_cpu_get_id()].table;
}
