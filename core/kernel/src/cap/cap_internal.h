#ifndef BHARAT_CAP_INTERNAL_H
#define BHARAT_CAP_INTERNAL_H

#include "capability.h"
#include "bharat_config.h"
#include "cap_policy.h"
#include <bharat/cpu_local.h>
#include "kernel_safety.h"
#include "hal/hal.h"
#include "hal/hal_timer.h"
#include "lib/base/string.h"
#include "atomic.h"
#include "process/process_limits.h"
#include "slab.h"
#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
#include <bharat/cap/cap_validate.h>

/* More than there are programs: the table of one that ended can stay for a while */
#define BH_CAP_CSPACES_PER_CORE (PROCESS_MAX_PER_CPU + 32U)
#define BH_CAP_CSPACE_SLOT_BITS 8U
#define BH_CAP_CSPACE_OWNER_BITS 5U
#define BH_CAP_CSPACE_SLOT_MASK ((UINT32_C(1) << BH_CAP_CSPACE_SLOT_BITS) - 1U)
#define BH_CAP_CSPACE_GENERATION_MAX \
    (UINT32_MAX >> BH_CAP_CSPACE_GENERATION_SHIFT)
#define BH_CAP_CSPACE_OWNER_SHIFT BH_CAP_CSPACE_SLOT_BITS
#define BH_CAP_CSPACE_GENERATION_SHIFT \
    (BH_CAP_CSPACE_SLOT_BITS + BH_CAP_CSPACE_OWNER_BITS)

#define BH_CAP_LOCATOR_NULL_CORE UINT16_MAX
#define BH_CAP_LOCATOR_NULL_SLOT UINT16_MAX

typedef struct {
    capability_table_t *table;
    uint32_t generation;
    bool uses_bootstrap_storage;
    /* Protected by the owner registry lifetime lock during create reservation. */
    bool reserved;
} bh_cap_cspace_registry_entry_t;

extern bh_cap_cspace_registry_entry_t g_cap_cspace_registry[MAX_CPUS][BH_CAP_CSPACES_PER_CORE];
extern capability_table_t g_cap_bootstrap_cspaces[MAX_CPUS];
extern bool g_cap_bootstrap_cspaces_used[MAX_CPUS];

/* A capability may be shared onwards across at most this many CPU boundaries, which
 * bounds the stack a revoke needs to follow it. */
#define BH_CAP_MAX_REMOTE_DEPTH 16U

/* Every parent/child/sibling list links entries of one owner core only. A child on
 * another CPU records its parent, and the parent's entry records that CPU in
 * remote_child_cores. The cap_tree_* calls therefore run on the owner core. */
/* Stops new lookups of root and of everything derived from it on this CPU. */
void cap_tree_mark_revoking(const bh_cap_locator_t *root);
/* Ends the memory and device access that was set up through that subtree and frees it,
 * children first. K_ERR_BUSY if an entry is still pinned. On any failure the entries
 * that remain are kept, and the call may be repeated. */
kstatus_t cap_tree_free(const bh_cap_locator_t *root);
/* Puts an entry, whose parent is on this CPU, into the parent's list of children. */
void cap_tree_link(capability_entry_t *parent, const capability_table_t *table, uint32_t slot);
/* Takes an entry out of its parent's list of children, if it is in one. */
void cap_tree_unlink(const bh_cap_locator_t *node);

/* Looks in root's subtree for the entry with the lowest position from "from" on that has
 * children on other CPUs. Improves *best, which starts at UINT32_MAX. False if the subtree
 * could not be read completely. */
bool cap_tree_find_share(const bh_cap_locator_t *root, uint32_t from, uint32_t *best,
                         bh_cap_locator_t *out, uint32_t *out_cores);

/* A place in the CSpaces of one CPU */
static inline uint32_t cap_position(const capability_table_t *table, uint32_t slot) {
    return table->registry_slot * BH_CAP_MAX_SLOTS + slot;
}
/* The entry that a list link names: its position on this CPU + 1 */
capability_entry_t *cap_entry_at(uint32_t link);

/* The entry in use that a capability id names, whatever its generation, or NULL. */
static inline capability_entry_t *cap_table_find(const capability_table_t *table,
                                                 uint32_t cap_id) {
    uint32_t index = bh_cap_index(cap_id);
    capability_entry_t *entry = index == 0U ? NULL : cap_table_entry(table, index - 1U);
    return entry != NULL && entry->in_use != 0U ? entry : NULL;
}

/* Adds slots if all are in use and the limit allows it. It allocates memory: call it on the
 * owner CPU with no lock held, before the lock is taken to fill a slot. */
void cap_table_make_room(capability_table_t *table);

/* Entries whose parent is on another CPU are not in any list of children. Their CPU keeps
 * them in lists of their own, by parent, so that a revoke finds them without a search. Call
 * add after the parent is set, and remove before it changes. */
#define BH_CAP_ARRIVAL_LISTS 16U
extern uint32_t g_cap_arrivals[MAX_CPUS][BH_CAP_ARRIVAL_LISTS]; /* positions + 1 */
void cap_arrival_add(capability_table_t *table, uint32_t slot);
void cap_arrival_remove(capability_table_t *table, uint32_t slot);

/* The other CPUs' part of a delegation or a revoke, over the kernel message fabric.
 * The caller must own the table and hold no lock: both calls wait for replies. */
kstatus_t cap_remote_install(const capability_entry_t *source,
                             const bh_cap_locator_t *parent,
                             const capability_table_t *dst,
                             cap_rights_mask_t rights, uint32_t *out_cap_id);
/* Asks the owner of source for a child of it, which this CPU then owns. */
kstatus_t cap_remote_fetch(const bh_cap_locator_t *source, const capability_table_t *dst,
                           cap_rights_mask_t rights, uint32_t *out_cap_id);
/* The same for a copy with all rights that only the kernel uses, see cap_copies.c. */
kstatus_t cap_remote_fetch_copy(const bh_cap_locator_t *source, const capability_table_t *dst,
                                uint32_t *out_cap_id);
/* Notes that this CPU ends an entry that was shared with other CPUs, before any of them is
 * asked to: offers that it made earlier no longer hold. */
void cap_remote_end_offers(void);
/* Checks that a live entry may get a child on core, and records that it has one. */
kstatus_t cap_share_with_core(capability_table_t *src, uint32_t cap_id, cap_rights_mask_t rights,
                              uint32_t core, capability_entry_t *out_source,
                              bh_cap_locator_t *out_parent);
/* The same for a working copy, which needs no right to delegate and has all rights. */
kstatus_t cap_copy_to_core(capability_table_t *src, uint32_t cap_id, uint32_t core,
                           capability_entry_t *out_source, bh_cap_locator_t *out_parent);
/* Whether this is the table in which this CPU keeps its working copies. */
bool cap_table_has_copies(const capability_table_t *table);
kstatus_t cap_remote_revoke(const bh_cap_locator_t *root);
bool cap_remote_cpu_ready(uint32_t core);
bool cap_type_can_cross_cores(cap_type_t type);

/* Weak hooks for objects that live as long as a capability to them does */
void bh_memory_object_acquire(uint64_t physical_base);
void bh_memory_object_release(uint64_t physical_base);
void executable_image_acquire(uint64_t image);
void executable_image_release(uint64_t image);
int ipc_endpoint_acquire_send_cap(uint64_t endpoint_obj_ref);
int ipc_endpoint_acquire_recv_cap(uint64_t endpoint_obj_ref);
int ipc_endpoint_release_send_cap(uint64_t endpoint_obj_ref);
int ipc_endpoint_release_recv_cap(uint64_t endpoint_obj_ref);

static inline void cap_object_ref_acquire(cap_type_t type, uint64_t object_ref, cap_rights_mask_t rights) {
    if (type == CAP_TYPE_MEMORY) bh_memory_object_acquire(object_ref);
    if (type == CAP_TYPE_EXECUTABLE) executable_image_acquire(object_ref);
    if (type != CAP_TYPE_ENDPOINT) return;
    if ((rights & CAP_RIGHT_ENDPOINT_SEND) != 0U) {
        (void)ipc_endpoint_acquire_send_cap(object_ref);
    }
    if ((rights & CAP_RIGHT_ENDPOINT_RECEIVE) != 0U) {
        (void)ipc_endpoint_acquire_recv_cap(object_ref);
    }
}

static inline void cap_object_ref_release(cap_type_t type, uint64_t object_ref, cap_rights_mask_t rights) {
    if (type == CAP_TYPE_MEMORY) bh_memory_object_release(object_ref);
    if (type == CAP_TYPE_EXECUTABLE) executable_image_release(object_ref);
    if (type != CAP_TYPE_ENDPOINT) return;
    if ((rights & CAP_RIGHT_ENDPOINT_SEND) != 0U) {
        (void)ipc_endpoint_release_send_cap(object_ref);
    }
    if ((rights & CAP_RIGHT_ENDPOINT_RECEIVE) != 0U) {
        (void)ipc_endpoint_release_recv_cap(object_ref);
    }
}

static inline bh_cap_locator_t cap_locator_null(void) {
    return (bh_cap_locator_t){
        .cspace_id = 0U,
        .owner_core = BH_CAP_LOCATOR_NULL_CORE,
        .slot = BH_CAP_LOCATOR_NULL_SLOT,
        .generation = 0U,
        .revocation_epoch = 0U,
    };
}

static inline bool cap_locator_same(const bh_cap_locator_t *a, const bh_cap_locator_t *b) {
    return a->cspace_id == b->cspace_id && a->owner_core == b->owner_core &&
           a->slot == b->slot && a->generation == b->generation;
}

static inline bool cap_locator_is_null(const bh_cap_locator_t *locator) {
    return locator->cspace_id == 0U;
}

static inline uint32_t cap_cspace_id_make(uint32_t owner_core, uint32_t slot,
                                          uint32_t generation) {
    return (generation << BH_CAP_CSPACE_GENERATION_SHIFT) |
           (owner_core << BH_CAP_CSPACE_OWNER_SHIFT) | (slot + 1U);
}

static inline bh_cap_locator_t cap_locator_make(const capability_table_t *table,
                                                uint32_t slot,
                                                uint32_t generation,
                                                uint32_t revocation_epoch) {
    if (table == NULL || slot >= BH_CAP_MAX_SLOTS) {
        return cap_locator_null();
    }

    return (bh_cap_locator_t){
        .cspace_id = table->cspace_id,
        .owner_core = table->owner_core,
        .slot = (uint16_t)slot,
        .generation = generation,
        .revocation_epoch = revocation_epoch,
    };
}

static inline capability_table_t *cap_locator_resolve_table(const bh_cap_locator_t *locator) {
    if (locator == NULL || cap_locator_is_null(locator) ||
        locator->owner_core >= MAX_CPUS) {
        return NULL;
    }

    uint32_t encoded_slot = locator->cspace_id & BH_CAP_CSPACE_SLOT_MASK;
    if (encoded_slot == 0U || encoded_slot > BH_CAP_CSPACES_PER_CORE) {
        return NULL;
    }

    uint32_t slot = encoded_slot - 1U;
    bh_cap_cspace_registry_entry_t *registered =
        &g_cap_cspace_registry[locator->owner_core][slot];
    capability_table_t *table = registered->table;
    if (table == NULL ||
        table->cspace_id != locator->cspace_id ||
        table->owner_core != locator->owner_core ||
        table->registry_slot != slot) {
        return NULL;
    }
    return table;
}

/* The locator must name an entry of a registered table, such as a link of a list does. */
static inline capability_entry_t *cap_locator_entry(const bh_cap_locator_t *locator) {
    return cap_table_entry(cap_locator_resolve_table(locator), locator->slot);
}

static inline void cap_lock_two_tables(capability_table_t* a, capability_table_t* b) {
    if (a == b) {
        spin_lock(&a->lock);
        return;
    }

    if ((a->numa_node < b->numa_node) ||
        (a->numa_node == b->numa_node && a < b)) {
        spin_lock(&a->lock);
        spin_lock(&b->lock);
    } else {
        spin_lock(&b->lock);
        spin_lock(&a->lock);
    }
}

static inline void cap_unlock_two_tables(capability_table_t* a, capability_table_t* b) {
    if (a == b) {
        spin_unlock(&a->lock);
        return;
    }
    spin_unlock(&a->lock);
    spin_unlock(&b->lock);
}

static inline int cap_rights_valid(cap_type_t type, uint64_t rights) {
    return cap_transfer_rights_valid(type, rights);
}

void cap_lock_tables_sorted(capability_table_t** tables, size_t count);
void cap_unlock_tables_sorted(capability_table_t** tables, size_t count);

bharat_cap_status_t kernel_cap_authority_resolver(
    bharat_cap_handle_t handle,
    bharat_cap_object_type_t expected_object_type,
    uint64_t expected_object_id,
    uint64_t required_rights,
    const bharat_cap_scope_t *required_scope,
    bharat_cap_validation_result_t *out_result);

#endif /* BHARAT_CAP_INTERNAL_H */
