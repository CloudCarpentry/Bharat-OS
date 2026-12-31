#include "cap_internal.h"
#include "capability/cap_access.h"
#include "sched/sched.h"
#include "time/ktime.h"

#define BH_CAP_PIN_DRAIN_NS (5 * BH_KTIME_NS_PER_MS)

typedef struct {
    bh_cap_locator_t parent;
    bh_cap_locator_t first_child;
    bh_cap_locator_t next_sibling;
    uint32_t active_pins;
    uint32_t remote_child_cores;
} cap_node_t;

/* Locks the table and returns the entry, or NULL if the locator is stale. */
static capability_entry_t *cap_node_lock(const bh_cap_locator_t *node,
                                         capability_table_t **out_table) {
    if (node->owner_core != hal_cpu_get_id()) {
        return NULL;
    }
    capability_table_t *table = cap_locator_resolve_table(node);
    if (table == NULL) {
        return NULL;
    }
    spin_lock(&table->lock);
    capability_entry_t *entry = cap_table_entry(table, node->slot);
    if (entry == NULL || entry->in_use == 0U || entry->generation != node->generation) {
        spin_unlock(&table->lock);
        return NULL;
    }
    *out_table = table;
    return entry;
}

static bool cap_node_read(const bh_cap_locator_t *node, cap_node_t *out) {
    capability_table_t *table;
    capability_entry_t *entry = cap_node_lock(node, &table);
    if (entry == NULL) {
        return false;
    }
    out->parent = entry->parent;
    out->first_child = entry->first_child;
    out->next_sibling = entry->next_sibling;
    out->active_pins = entry->active_pins;
    out->remote_child_cores = entry->remote_child_cores;
    spin_unlock(&table->lock);
    return true;
}

static bool cap_node_set_state(const bh_cap_locator_t *node, cap_state_t state) {
    capability_table_t *table;
    capability_entry_t *entry = cap_node_lock(node, &table);
    if (entry == NULL) {
        return false;
    }
    entry->state = state;
    if (entry->remote_child_cores != 0U) {
        cap_remote_end_offers();
    }
    spin_unlock(&table->lock);
    return true;
}

static void cap_node_set_first_child(const bh_cap_locator_t *node,
                                     bh_cap_locator_t child) {
    capability_table_t *table;
    capability_entry_t *entry = cap_node_lock(node, &table);
    if (entry != NULL) {
        entry->first_child = child;
        spin_unlock(&table->lock);
    }
}

/* Moves to the next entry of root's subtree, parents before children. Never leaves
 * the subtree: the siblings of root itself are not part of it. */
static bool cap_tree_next(const bh_cap_locator_t *root, bh_cap_locator_t *current) {
    cap_node_t node;
    if (!cap_node_read(current, &node)) {
        return false;
    }
    if (!cap_locator_is_null(&node.first_child)) {
        *current = node.first_child;
        return true;
    }
    while (!cap_locator_same(current, root)) {
        if (!cap_locator_is_null(&node.next_sibling)) {
            *current = node.next_sibling;
            return true;
        }
        *current = node.parent;
        if (!cap_node_read(current, &node)) {
            return false;
        }
    }
    return false;
}

void cap_tree_mark_revoking(const bh_cap_locator_t *root) {
    bh_cap_locator_t current = *root;
    do {
        (void)cap_node_set_state(&current, CAP_STATE_REVOKING);
    } while (cap_tree_next(root, &current));
}

/* False only if every entry of root's subtree was read and none was ever shared with
 * another CPU. A share is recorded before it is sent and stays recorded if it fails, so
 * one that timed out counts. Call after cap_tree_mark_revoking(), which ends new ones. */
static bool cap_tree_may_have_left_cpu(const bh_cap_locator_t *root) {
    bh_cap_locator_t current = *root;
    cap_node_t node;
    do {
        if (!cap_node_read(&current, &node) || node.remote_child_cores != 0U) {
            return true;
        }
    } while (cap_tree_next(root, &current));
    return !cap_locator_same(&current, root); /* the walk ended early */
}

bool cap_tree_find_share(const bh_cap_locator_t *root, uint32_t from, uint32_t *best,
                         bh_cap_locator_t *out, uint32_t *out_cores) {
    bh_cap_locator_t current = *root;
    cap_node_t node;
    do {
        if (!cap_node_read(&current, &node)) {
            return false;
        }
        uint32_t position = cap_position(cap_locator_resolve_table(&current), current.slot);
        if (node.remote_child_cores != 0U && position >= from && position < *best) {
            *best = position;
            *out = current;
            *out_cores = node.remote_child_cores;
        }
    } while (cap_tree_next(root, &current));
    return cap_locator_same(&current, root);
}

/* The neighbours in a list may be in other tables of this CPU, which only this CPU changes.
 * So their locks are not taken: see cap_arrival_add(). */
void cap_tree_link(capability_entry_t *parent, const capability_table_t *table, uint32_t slot) {
    capability_entry_t *entry = cap_table_entry(table, slot);
    const bh_cap_locator_t *first = &parent->first_child;
    entry->list_prev = 0U;
    entry->next_sibling = *first;
    if (!cap_locator_is_null(first)) {
        cap_locator_entry(first)->list_prev = cap_position(table, slot) + 1U;
    }
    parent->first_child = cap_locator_make(table, slot, entry->generation,
                                           (uint32_t)entry->revocation_epoch);
}

void cap_tree_unlink(const bh_cap_locator_t *node) {
    capability_table_t *table;
    capability_entry_t *entry = cap_node_lock(node, &table);
    if (entry == NULL) {
        return;
    }
    bh_cap_locator_t parent = entry->parent;
    bh_cap_locator_t next = entry->next_sibling;
    uint32_t previous = entry->list_prev;
    if (cap_locator_is_null(&parent) || parent.owner_core != node->owner_core) {
        spin_unlock(&table->lock);
        return;
    }
    entry->next_sibling = cap_locator_null();
    entry->list_prev = 0U;
    spin_unlock(&table->lock);

    if (previous != 0U) {
        cap_entry_at(previous)->next_sibling = next;
    } else {
        cap_node_set_first_child(&parent, next);
    }
    if (!cap_locator_is_null(&next)) {
        cap_locator_entry(&next)->list_prev = previous;
    }
}

static void cap_node_free(const bh_cap_locator_t *node) {
    capability_table_t *table;
    capability_entry_t *entry = cap_node_lock(node, &table);
    if (entry == NULL) {
        return;
    }
    cap_type_t type = entry->type;
    uint64_t object_ref = entry->object_ref;
    uint64_t rights = entry->rights;
    const uint32_t cap_id = (node->slot + 1U) | (entry->generation << BH_CAP_GEN_SHIFT);

    cap_arrival_remove(table, node->slot);
    entry->rights = 0U;
    entry->flags = 0U;
    entry->object_ref = 0U;
    entry->active_pins = 0U;
    entry->scope_id = 0U;
    entry->parent = cap_locator_null();
    entry->first_child = cap_locator_null();
    entry->next_sibling = cap_locator_null();
    entry->remote_child_cores = 0U;
    entry->remote_depth = 0U;
    entry->generation = bh_cap_generation_next(entry->generation);
    entry->state = CAP_STATE_FREE;
    entry->in_use = 0U;
    bh_id_allocator_free(&table->id_allocator, node->slot);
    spin_unlock(&table->lock);

    if (type == CAP_TYPE_MEMORY) {
        /* While they wait the memory is still theirs, so nobody waits for a word in memory
         * that is used for something else */
        thread_wait_end_through(table, cap_id);
    }
    cap_object_ref_release(type, object_ref, rights);
}

kstatus_t cap_tree_free(const bh_cap_locator_t *root) {
    bh_cap_locator_t current = *root;
    cap_node_t node;
    while (cap_node_read(&current, &node)) {
        if (!cap_locator_is_null(&node.first_child)) {
            current = node.first_child;
            continue;
        }
        if (node.active_pins != 0U) {
            return K_ERR_BUSY;
        }
        kstatus_t status = cap_access_end_capability(&current);
        if (status != K_OK) {
            return status;
        }
        if (cap_locator_same(&current, root)) {
            cap_tree_unlink(root);
            cap_node_free(root);
            return K_OK;
        }
        /* A leaf reached this way is always the first child of its parent */
        cap_tree_unlink(&current);
        cap_node_free(&current);
        current = node.parent;
    }
    return cap_locator_same(&current, root) ? K_OK : K_ERR_BAD_STATE;
}

static kstatus_t cap_free_when_unpinned(const bh_cap_locator_t *root) {
    extern void arch_cpu_relax(void);
    kstatus_t status = cap_tree_free(root);
    if (status != K_ERR_BUSY) {
        return status; /* early boot revokes before there is a clock to read */
    }
    bh_kdeadline_t deadline = bh_deadline_after_ns(BH_CAP_PIN_DRAIN_NS);
    while (status == K_ERR_BUSY && !bh_deadline_expired(deadline)) {
        arch_cpu_relax();
        status = cap_tree_free(root);
    }
    return status;
}

int cap_table_revoke(capability_table_t *table, uint32_t cap_id) {
    if (!BHARAT_PTR_NON_NULL(table) || cap_id == 0U) {
        return -1;
    }
    if (table->owner_core != hal_cpu_get_id()) {
        return K_ERR_CAP_OWNERSHIP;
    }

    uint32_t slot = bh_cap_index(cap_id) - 1U;

    /* The epoch rises before any other CPU is asked. A root that an earlier, failed
     * attempt left behind may be revoked again. */
    spin_lock(&table->lock);
    capability_entry_t *entry = cap_table_find(table, cap_id);
    if (entry == NULL || entry->state == CAP_STATE_FREE ||
        !bh_cap_generation_matches(entry->generation, bh_cap_generation(cap_id))) {
        spin_unlock(&table->lock);
        return CAP_REVOKE_NO_ENTRY;
    }
    entry->state = CAP_STATE_REVOKING;
    entry->revocation_epoch++;
    bh_cap_locator_t root = cap_locator_make(table, slot, entry->generation,
                                             (uint32_t)entry->revocation_epoch);
    spin_unlock(&table->lock);

    cap_tree_mark_revoking(&root);

    /* Asking the other CPUs starts with a search of every CSpace of this one */
    kstatus_t status = cap_tree_may_have_left_cpu(&root) ? cap_remote_revoke(&root) : K_OK;
    if (status == K_OK) {
        status = cap_free_when_unpinned(&root);
    }
    if (status != K_OK) {
        /* Nothing may be reused while a CPU has not answered, an entry is pinned, or
         * memory can still be reached through it */
        (void)cap_node_set_state(&root, CAP_STATE_QUARANTINED);
        return (status == K_ERR_BUSY) ? K_ERR_TIMEOUT : status;
    }
    return 0;
}
