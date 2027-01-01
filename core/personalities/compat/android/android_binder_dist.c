#include "compat/android/android_binder_dist.h"
#include "compat/android/android_security.h"
#include <stddef.h>
#include <stdint.h>
#include "lib/base/string.h"

#include "personality/translation_events.h"

#define BINDER_MAX_NODES                 64U
#define BINDER_MAX_CORES                 ANDROID_BINDER_MAX_CORES
#define BINDER_QUEUE_CAPACITY            ANDROID_BINDER_QUEUE_CAPACITY
#define BINDER_MAX_DEATH_WATCHERS        64U
#define BINDER_MAX_DEATH_NOTIFICATIONS   128U
#define BINDER_MAX_GENERATION_RECORDS    256U
#define BINDER_INLINE_PAYLOAD_CAPACITY   ANDROID_BINDER_INLINE_PAYLOAD_MAX

typedef struct {
    uint32_t service_id;
    uint32_t home_core;
    uint32_t generation;
    uint32_t owner_pid;
    uint32_t owner_sid;
    uint32_t ref_count;
    int is_alive;
} bh_binder_node_internal_t;

typedef struct {
    uint32_t service_id;
    uint32_t generation;
    int is_used;
} bh_binder_generation_record_t;

typedef struct {
    android_binder_handle_t handle;
    void* cookie;
    int is_active;
} bh_binder_death_watcher_t;

typedef struct {
    android_binder_transaction_t txn;
    uint8_t payload[BINDER_INLINE_PAYLOAD_CAPACITY];
} bh_binder_queue_entry_t;

typedef struct {
    bh_binder_queue_entry_t queue[BINDER_QUEUE_CAPACITY];
    uint32_t head;
    uint32_t tail;
    uint32_t count;
} bh_binder_core_ring_t;

typedef struct {
    android_binder_handle_t handle;
    void* cookie;
} bh_binder_notification_record_t;

static bh_binder_node_internal_t g_binder_nodes[BINDER_MAX_NODES];
static bh_binder_generation_record_t g_binder_generations[BINDER_MAX_GENERATION_RECORDS];
static bh_binder_death_watcher_t g_binder_death_watchers[BINDER_MAX_DEATH_WATCHERS];
static bh_binder_core_ring_t g_binder_tx_rings[BINDER_MAX_CORES];
static bh_binder_core_ring_t g_binder_reply_rings[BINDER_MAX_CORES];
static bh_binder_notification_record_t g_binder_notifications[BINDER_MAX_DEATH_NOTIFICATIONS];
static uint32_t g_binder_notif_head = 0U;
static uint32_t g_binder_notif_tail = 0U;
static uint32_t g_binder_notif_count = 0U;
static android_binder_diagnostics_t g_binder_diag;
static int g_binder_dist_initialized = 0;

static void binder_counter_inc(uint32_t* counter) {
    if (*counter < UINT32_MAX) {
        (*counter)++;
    }
}

static void binder_counter_add(uint32_t* counter, uint32_t amount) {
    if (*counter > UINT32_MAX - amount) {
        *counter = UINT32_MAX;
    } else {
        *counter += amount;
    }
}

static void android_binder_dist_ensure_init(void) {
    if (!g_binder_dist_initialized) {
        memset(g_binder_nodes, 0, sizeof(g_binder_nodes));
        memset(g_binder_generations, 0, sizeof(g_binder_generations));
        memset(g_binder_death_watchers, 0, sizeof(g_binder_death_watchers));
        memset(g_binder_tx_rings, 0, sizeof(g_binder_tx_rings));
        memset(g_binder_reply_rings, 0, sizeof(g_binder_reply_rings));
        memset(g_binder_notifications, 0, sizeof(g_binder_notifications));
        memset(&g_binder_diag, 0, sizeof(g_binder_diag));
        g_binder_notif_head = 0U;
        g_binder_notif_tail = 0U;
        g_binder_notif_count = 0U;

        /* Node 0 is the ServiceManager bootstrap root on core 0. */
        g_binder_nodes[0].service_id = 0U;
        g_binder_nodes[0].home_core = 0U;
        g_binder_nodes[0].generation = 1U;
        g_binder_nodes[0].owner_pid = 1U;
        g_binder_nodes[0].owner_sid = ANDROID_SEC_SID_SERVICEMANAGER;
        g_binder_nodes[0].ref_count = 1U;
        g_binder_nodes[0].is_alive = 1;

        g_binder_generations[0].service_id = 0U;
        g_binder_generations[0].generation = 1U;
        g_binder_generations[0].is_used = 1;

        g_binder_dist_initialized = 1;
    }
}

static int binder_is_root_bootstrap_target(const android_binder_handle_t* handle) {
    return handle->service_id == 0U && handle->home_core == 0U;
}

static int binder_generation_allowed(const android_binder_handle_t* handle) {
    if (handle->generation == 0U) {
        /* Generation zero is a legacy bootstrap exception for the root only. */
        return binder_is_root_bootstrap_target(handle);
    }
    return 1;
}

static int binder_rights_supported(uint32_t rights_flags) {
    return (rights_flags & ~ANDROID_BINDER_RIGHT_MASK) == 0U;
}

static bh_binder_node_internal_t* binder_find_live_node(uint32_t service_id) {
    for (size_t i = 0; i < BINDER_MAX_NODES; i++) {
        if (g_binder_nodes[i].is_alive && g_binder_nodes[i].service_id == service_id) {
            return &g_binder_nodes[i];
        }
    }
    return NULL;
}

static bh_binder_generation_record_t* binder_find_generation_record(uint32_t service_id) {
    for (size_t i = 0; i < BINDER_MAX_GENERATION_RECORDS; i++) {
        if (g_binder_generations[i].is_used &&
            g_binder_generations[i].service_id == service_id) {
            return &g_binder_generations[i];
        }
    }
    return NULL;
}

static bh_binder_generation_record_t* binder_find_free_generation_record(void) {
    for (size_t i = 0; i < BINDER_MAX_GENERATION_RECORDS; i++) {
        if (!g_binder_generations[i].is_used) {
            return &g_binder_generations[i];
        }
    }
    return NULL;
}

static int binder_resolve_target(const android_binder_handle_t* target,
                                 bh_binder_node_internal_t** out_node) {
    if (target->home_core >= BINDER_MAX_CORES) {
        binder_counter_inc(&g_binder_diag.invalid_core_rejections);
        return ANDROID_BINDER_ERR_INVALID_CORE;
    }

    if (!binder_generation_allowed(target)) {
        binder_counter_inc(&g_binder_diag.stale_handle_rejections);
        return ANDROID_BINDER_ERR_STALE_HANDLE;
    }

    if (!binder_rights_supported(target->rights_flags)) {
        binder_counter_inc(&g_binder_diag.malformed_rejections);
        return ANDROID_BINDER_ERR_MALFORMED;
    }

    if (!binder_is_root_bootstrap_target(target) &&
        (target->rights_flags & ANDROID_BINDER_RIGHT_CALL) == 0U) {
        binder_counter_inc(&g_binder_diag.access_denied_rejections);
        return ANDROID_BINDER_ERR_ACCESS_DENIED;
    }

    bh_binder_node_internal_t* node = binder_find_live_node(target->service_id);
    if (!node) {
        return ANDROID_BINDER_ERR_NOT_FOUND;
    }

    if (target->home_core != node->home_core) {
        binder_counter_inc(&g_binder_diag.stale_handle_rejections);
        return ANDROID_BINDER_ERR_STALE_HANDLE;
    }

    if (target->generation != 0U && target->generation != node->generation) {
        binder_counter_inc(&g_binder_diag.stale_handle_rejections);
        return ANDROID_BINDER_ERR_STALE_HANDLE;
    }

    *out_node = node;
    return 0;
}

static int binder_resolve_sender_sid(const android_binder_transaction_t* txn,
                                     int root_bootstrap,
                                     android_sec_sid_t* out_sid) {
    uint32_t sid = txn->sender_sid;
    if (sid == 0U) {
        if (!root_bootstrap) {
            binder_counter_inc(&g_binder_diag.access_denied_rejections);
            return ANDROID_BINDER_ERR_ACCESS_DENIED;
        }
        sid = ANDROID_SEC_SID_INIT;
    }
    if (sid >= ANDROID_SEC_SID_MAX) {
        binder_counter_inc(&g_binder_diag.access_denied_rejections);
        return ANDROID_BINDER_ERR_ACCESS_DENIED;
    }
    *out_sid = sid;
    return 0;
}

static int binder_validate_payload(const android_binder_transaction_t* txn) {
    if (txn->payload_size > 0U) {
        if (!txn->payload_ptr ||
            txn->payload_size > BINDER_INLINE_PAYLOAD_CAPACITY) {
            binder_counter_inc(&g_binder_diag.invalid_payload_rejections);
            return ANDROID_BINDER_ERR_INVALID_PAYLOAD;
        }
    }
    return 0;
}

static int binder_ring_enqueue(bh_binder_core_ring_t* ring,
                               const android_binder_transaction_t* txn,
                               uint32_t* full_counter) {
    if (ring->count >= BINDER_QUEUE_CAPACITY) {
        binder_counter_inc(full_counter);
        return ANDROID_BINDER_ERR_QUEUE_FULL;
    }

    bh_binder_queue_entry_t* entry = &ring->queue[ring->tail];
    entry->txn = *txn;
    if (txn->payload_size > 0U) {
        memcpy(entry->payload, txn->payload_ptr, txn->payload_size);
        entry->txn.payload_ptr = entry->payload;
        binder_counter_inc(&g_binder_diag.payload_copies);
        binder_counter_add(&g_binder_diag.payload_copy_bytes, txn->payload_size);
    } else {
        entry->txn.payload_ptr = NULL;
    }

    ring->tail = (ring->tail + 1U) % BINDER_QUEUE_CAPACITY;
    ring->count++;
    return 0;
}

static int binder_notification_push(const android_binder_handle_t* handle, void* cookie) {
    if (g_binder_notif_count >= BINDER_MAX_DEATH_NOTIFICATIONS) {
        binder_counter_inc(&g_binder_diag.death_notifications_dropped);
        return ANDROID_BINDER_ERR_NO_SPACE;
    }
    g_binder_notifications[g_binder_notif_tail].handle = *handle;
    g_binder_notifications[g_binder_notif_tail].cookie = cookie;
    g_binder_notif_tail = (g_binder_notif_tail + 1U) % BINDER_MAX_DEATH_NOTIFICATIONS;
    g_binder_notif_count++;
    return 0;
}

static void binder_ring_purge_service(bh_binder_core_ring_t* ring,
                                      uint32_t service_id,
                                      uint32_t* cancelled_counter) {
    uint32_t original = ring->count;
    uint32_t kept = 0U;
    for (uint32_t i = 0; i < original; i++) {
        uint32_t idx = (ring->head + i) % BINDER_QUEUE_CAPACITY;
        if (ring->queue[idx].txn.target.service_id == service_id) {
            binder_counter_inc(cancelled_counter);
            continue;
        }
        if (kept != i) {
            uint32_t dst = (ring->head + kept) % BINDER_QUEUE_CAPACITY;
            ring->queue[dst] = ring->queue[idx];
        }
        kept++;
    }
    ring->count = kept;
    ring->tail = (ring->head + kept) % BINDER_QUEUE_CAPACITY;
}

int android_binder_dist_init_core(android_binder_endpoint_t* endpoint, uint32_t core_id) {
    if (!endpoint) {
        return ANDROID_BINDER_ERR_INVALID_PARAM;
    }

    if (core_id >= BINDER_MAX_CORES) {
        binder_counter_inc(&g_binder_diag.invalid_core_rejections);
        return ANDROID_BINDER_ERR_INVALID_CORE;
    }

    android_binder_dist_ensure_init();

    endpoint->core_id = core_id;
    endpoint->local_node_id = core_id + 1U;
    endpoint->rx_ring = &g_binder_tx_rings[core_id];
    endpoint->tx_ring = &g_binder_reply_rings[core_id];
    endpoint->local_worker_queue = NULL;

    return 0;
}

int android_binder_node_register(uint32_t service_id, uint32_t home_core,
                                 uint32_t owner_pid, uint32_t owner_sid,
                                 android_binder_handle_t* out_handle) {
    if (!out_handle) {
        return ANDROID_BINDER_ERR_INVALID_PARAM;
    }

    if (home_core >= BINDER_MAX_CORES) {
        binder_counter_inc(&g_binder_diag.invalid_core_rejections);
        return ANDROID_BINDER_ERR_INVALID_CORE;
    }

    if (owner_sid >= ANDROID_SEC_SID_MAX) {
        binder_counter_inc(&g_binder_diag.malformed_rejections);
        return ANDROID_BINDER_ERR_MALFORMED;
    }

    android_binder_dist_ensure_init();

    uint32_t effective_sid = owner_sid ? owner_sid : ANDROID_SEC_SID_APP;

    /* Duplicate registration: same owner acquires a bounded reference. */
    for (size_t i = 0; i < BINDER_MAX_NODES; i++) {
        if (g_binder_nodes[i].is_alive &&
            g_binder_nodes[i].service_id == service_id) {
            int same_owner = (g_binder_nodes[i].owner_pid == owner_pid &&
                              g_binder_nodes[i].owner_sid == effective_sid);
            int root_bootstrap = (service_id == 0U &&
                                  (effective_sid == ANDROID_SEC_SID_SERVICEMANAGER ||
                                   effective_sid == ANDROID_SEC_SID_INIT ||
                                   effective_sid == ANDROID_SEC_SID_KERNEL));
            if (!same_owner && !root_bootstrap) {
                binder_counter_inc(&g_binder_diag.duplicate_registration_rejections);
                binder_counter_inc(&g_binder_diag.access_denied_rejections);
                return ANDROID_BINDER_ERR_ACCESS_DENIED;
            }
            if (g_binder_nodes[i].ref_count >= ANDROID_BINDER_MAX_REFS_PER_NODE ||
                g_binder_nodes[i].ref_count == UINT32_MAX) {
                binder_counter_inc(&g_binder_diag.refcount_overflow_rejections);
                return ANDROID_BINDER_ERR_REF_OVERFLOW;
            }
            g_binder_nodes[i].ref_count++;
            binder_counter_inc(&g_binder_diag.duplicate_reference_accepts);
            out_handle->service_id = service_id;
            out_handle->home_core = g_binder_nodes[i].home_core;
            out_handle->generation = g_binder_nodes[i].generation;
            out_handle->rights_flags = ANDROID_BINDER_RIGHT_MASK;
            return 0;
        }
    }

    bh_binder_generation_record_t* gen_rec = binder_find_generation_record(service_id);
    bh_binder_generation_record_t* new_gen_rec = NULL;
    uint32_t base_generation = 0U;

    if (gen_rec) {
        base_generation = gen_rec->generation;
    } else {
        new_gen_rec = binder_find_free_generation_record();
        if (!new_gen_rec) {
            return ANDROID_BINDER_ERR_NO_SPACE;
        }
    }

    if (base_generation >= UINT32_MAX) {
        binder_counter_inc(&g_binder_diag.generation_exhausted_rejections);
        return ANDROID_BINDER_ERR_GEN_EXHAUSTED;
    }
    uint32_t next_generation = base_generation + 1U;

    bh_binder_node_internal_t* free_node = NULL;
    for (size_t i = 0; i < BINDER_MAX_NODES; i++) {
        if (!g_binder_nodes[i].is_alive) {
            free_node = &g_binder_nodes[i];
            break;
        }
    }
    if (!free_node) {
        return ANDROID_BINDER_ERR_NO_SPACE;
    }

    free_node->service_id = service_id;
    free_node->home_core = home_core;
    free_node->generation = next_generation;
    free_node->owner_pid = owner_pid;
    free_node->owner_sid = effective_sid;
    free_node->ref_count = 1U;
    free_node->is_alive = 1;

    if (gen_rec) {
        gen_rec->generation = next_generation;
    } else {
        new_gen_rec->service_id = service_id;
        new_gen_rec->generation = next_generation;
        new_gen_rec->is_used = 1;
    }

    binder_counter_inc(&g_binder_diag.nodes_registered);

    out_handle->service_id = service_id;
    out_handle->home_core = home_core;
    out_handle->generation = next_generation;
    out_handle->rights_flags = ANDROID_BINDER_RIGHT_MASK;
    return 0;
}

int android_binder_node_destroy(uint32_t service_id) {
    android_binder_dist_ensure_init();

    if (service_id == 0U) {
        /* Bootstrap root is protected from destruction. */
        binder_counter_inc(&g_binder_diag.access_denied_rejections);
        return ANDROID_BINDER_ERR_ACCESS_DENIED;
    }

    bh_binder_node_internal_t* node = binder_find_live_node(service_id);
    if (!node) {
        return ANDROID_BINDER_ERR_NOT_FOUND;
    }

    uint32_t old_generation = node->generation;
    node->is_alive = 0;
    if (node->generation < UINT32_MAX) {
        node->generation++;
    }
    node->ref_count = 0U;

    bh_binder_generation_record_t* gen_rec = binder_find_generation_record(service_id);
    if (!gen_rec) {
        gen_rec = binder_find_free_generation_record();
        if (gen_rec) {
            gen_rec->service_id = service_id;
            gen_rec->is_used = 1;
        }
    }
    if (gen_rec) {
        gen_rec->generation = node->generation;
    }

    for (size_t core = 0; core < BINDER_MAX_CORES; core++) {
        binder_ring_purge_service(&g_binder_tx_rings[core], service_id,
                                  &g_binder_diag.pending_tx_cancelled_on_destroy);
        binder_ring_purge_service(&g_binder_reply_rings[core], service_id,
                                  &g_binder_diag.pending_reply_cancelled_on_destroy);
    }

    for (size_t w = 0; w < BINDER_MAX_DEATH_WATCHERS; w++) {
        if (!g_binder_death_watchers[w].is_active ||
            g_binder_death_watchers[w].handle.service_id != service_id ||
            g_binder_death_watchers[w].handle.generation != old_generation) {
            continue;
        }
        g_binder_death_watchers[w].is_active = 0;
        if (binder_notification_push(&g_binder_death_watchers[w].handle,
                                     g_binder_death_watchers[w].cookie) == 0) {
            binder_counter_inc(&g_binder_diag.death_notifications_delivered);
        }
    }

    binder_counter_inc(&g_binder_diag.nodes_destroyed);
    return 0;
}

int android_binder_transact(android_binder_transaction_t* txn) {
    if (!txn) {
        return ANDROID_BINDER_ERR_INVALID_PARAM;
    }

    android_binder_dist_ensure_init();
    bh_translation_event_record(BH_TRANSLATION_EVENT_BOUNDARY_ENTER);

    int root_bootstrap = binder_is_root_bootstrap_target(&txn->target);
    int rc = 0;

    if (txn->type != BINDER_TRANS_SYNC &&
        txn->type != BINDER_TRANS_ASYNC &&
        !(txn->type == 0 && root_bootstrap)) {
        binder_counter_inc(&g_binder_diag.malformed_rejections);
        rc = ANDROID_BINDER_ERR_MALFORMED;
        goto reject;
    }

    android_sec_sid_t sender_sid = ANDROID_SEC_SID_INVALID;
    rc = binder_resolve_sender_sid(txn, root_bootstrap, &sender_sid);
    if (rc < 0) {
        goto reject;
    }

    bh_binder_node_internal_t* target_node = NULL;
    rc = binder_resolve_target(&txn->target, &target_node);
    if (rc < 0) {
        goto reject;
    }

    uint32_t action = txn->code ? txn->code : ANDROID_BINDER_ACTION_CALL;
    if (android_sec_check_binder_access(sender_sid, target_node->owner_sid, action) < 0) {
        binder_counter_inc(&g_binder_diag.access_denied_rejections);
        rc = ANDROID_BINDER_ERR_ACCESS_DENIED;
        goto reject;
    }

    rc = binder_validate_payload(txn);
    if (rc < 0) {
        goto reject;
    }

    uint32_t dest_core = target_node->home_core;
    rc = binder_ring_enqueue(&g_binder_tx_rings[dest_core], txn,
                             &g_binder_diag.tx_queue_full_rejections);
    if (rc < 0) {
        goto reject;
    }

    binder_counter_inc(&g_binder_diag.transactions_accepted);
    bh_translation_event_record(BH_TRANSLATION_EVENT_FALLBACK);
    bh_translation_event_record(BH_TRANSLATION_EVENT_BOUNDARY_EXIT);
    return 0;

reject:
    binder_counter_inc(&g_binder_diag.transactions_rejected);
    bh_translation_event_record(BH_TRANSLATION_EVENT_FALLBACK);
    bh_translation_event_record(BH_TRANSLATION_EVENT_BOUNDARY_EXIT);
    return rc;
}

int android_binder_reply(android_binder_transaction_t* reply_txn) {
    if (!reply_txn) {
        return ANDROID_BINDER_ERR_INVALID_PARAM;
    }

    android_binder_dist_ensure_init();
    bh_translation_event_record(BH_TRANSLATION_EVENT_BOUNDARY_ENTER);

    int root_bootstrap = binder_is_root_bootstrap_target(&reply_txn->target);
    int rc = 0;

    if (reply_txn->type != BINDER_REPLY_SYNC &&
        !(reply_txn->type == 0 && root_bootstrap)) {
        binder_counter_inc(&g_binder_diag.malformed_rejections);
        rc = ANDROID_BINDER_ERR_MALFORMED;
        goto reject;
    }

    android_sec_sid_t sender_sid = ANDROID_SEC_SID_INVALID;
    rc = binder_resolve_sender_sid(reply_txn, root_bootstrap, &sender_sid);
    if (rc < 0) {
        goto reject;
    }

    bh_binder_node_internal_t* target_node = NULL;
    rc = binder_resolve_target(&reply_txn->target, &target_node);
    if (rc < 0) {
        goto reject;
    }

    uint32_t action = reply_txn->code ? reply_txn->code : ANDROID_BINDER_ACTION_CALL;
    if (android_sec_check_binder_access(sender_sid, target_node->owner_sid, action) < 0) {
        binder_counter_inc(&g_binder_diag.access_denied_rejections);
        rc = ANDROID_BINDER_ERR_ACCESS_DENIED;
        goto reject;
    }

    rc = binder_validate_payload(reply_txn);
    if (rc < 0) {
        goto reject;
    }

    uint32_t return_core = target_node->home_core;
    rc = binder_ring_enqueue(&g_binder_reply_rings[return_core], reply_txn,
                             &g_binder_diag.reply_queue_full_rejections);
    if (rc < 0) {
        goto reject;
    }

    binder_counter_inc(&g_binder_diag.replies_accepted);
    bh_translation_event_record(BH_TRANSLATION_EVENT_FALLBACK);
    bh_translation_event_record(BH_TRANSLATION_EVENT_BOUNDARY_EXIT);
    return 0;

reject:
    binder_counter_inc(&g_binder_diag.replies_rejected);
    bh_translation_event_record(BH_TRANSLATION_EVENT_FALLBACK);
    bh_translation_event_record(BH_TRANSLATION_EVENT_BOUNDARY_EXIT);
    return rc;
}

int android_binder_link_to_death(android_binder_handle_t handle, void* cookie) {
    if (!cookie) {
        return ANDROID_BINDER_ERR_INVALID_PARAM;
    }

    android_binder_dist_ensure_init();

    if (handle.home_core >= BINDER_MAX_CORES) {
        binder_counter_inc(&g_binder_diag.invalid_core_rejections);
        return ANDROID_BINDER_ERR_INVALID_CORE;
    }
    if (!binder_generation_allowed(&handle)) {
        binder_counter_inc(&g_binder_diag.stale_handle_rejections);
        return ANDROID_BINDER_ERR_STALE_HANDLE;
    }
    if (!binder_rights_supported(handle.rights_flags)) {
        binder_counter_inc(&g_binder_diag.malformed_rejections);
        return ANDROID_BINDER_ERR_MALFORMED;
    }

    bh_binder_node_internal_t* node = binder_find_live_node(handle.service_id);
    if (!node) {
        return ANDROID_BINDER_ERR_NOT_FOUND;
    }
    if (handle.home_core != node->home_core ||
        (handle.generation != 0U && handle.generation != node->generation)) {
        binder_counter_inc(&g_binder_diag.stale_handle_rejections);
        return ANDROID_BINDER_ERR_STALE_HANDLE;
    }

    for (size_t i = 0; i < BINDER_MAX_DEATH_WATCHERS; i++) {
        if (!g_binder_death_watchers[i].is_active) {
            g_binder_death_watchers[i].handle = handle;
            g_binder_death_watchers[i].cookie = cookie;
            g_binder_death_watchers[i].is_active = 1;
            binder_counter_inc(&g_binder_diag.death_watchers_registered);
            return 0;
        }
    }

    return ANDROID_BINDER_ERR_NO_SPACE;
}

static int binder_ring_copy_head(bh_binder_core_ring_t* ring,
                                 android_binder_transaction_t* out_txn,
                                 void* payload_buf, uint32_t payload_cap) {
    if (ring->count == 0U) {
        return ANDROID_BINDER_ERR_EMPTY;
    }

    bh_binder_queue_entry_t* entry = &ring->queue[ring->head];
    if (entry->txn.payload_size > 0U) {
        if (!payload_buf || payload_cap < entry->txn.payload_size) {
            binder_counter_inc(&g_binder_diag.invalid_payload_rejections);
            return ANDROID_BINDER_ERR_INVALID_PAYLOAD;
        }
        memcpy(payload_buf, entry->payload, entry->txn.payload_size);
        *out_txn = entry->txn;
        out_txn->payload_ptr = payload_buf;
    } else {
        *out_txn = entry->txn;
        out_txn->payload_ptr = NULL;
    }
    return 0;
}

int android_binder_peek(uint32_t core_id, int is_reply,
                        android_binder_transaction_t* out_txn,
                        void* payload_buf, uint32_t payload_cap) {
    if (!out_txn) {
        return ANDROID_BINDER_ERR_INVALID_PARAM;
    }

    android_binder_dist_ensure_init();

    if (core_id >= BINDER_MAX_CORES) {
        binder_counter_inc(&g_binder_diag.invalid_core_rejections);
        return ANDROID_BINDER_ERR_INVALID_CORE;
    }

    bh_binder_core_ring_t* ring = is_reply ? &g_binder_reply_rings[core_id]
                                           : &g_binder_tx_rings[core_id];
    return binder_ring_copy_head(ring, out_txn, payload_buf, payload_cap);
}

int android_binder_dequeue(uint32_t core_id, int is_reply,
                           android_binder_transaction_t* out_txn,
                           void* payload_buf, uint32_t payload_cap) {
    if (!out_txn) {
        return ANDROID_BINDER_ERR_INVALID_PARAM;
    }

    android_binder_dist_ensure_init();

    if (core_id >= BINDER_MAX_CORES) {
        binder_counter_inc(&g_binder_diag.invalid_core_rejections);
        return ANDROID_BINDER_ERR_INVALID_CORE;
    }

    bh_binder_core_ring_t* ring = is_reply ? &g_binder_reply_rings[core_id]
                                           : &g_binder_tx_rings[core_id];
    if (ring->count == 0U) {
        return ANDROID_BINDER_ERR_EMPTY;
    }

    int rc = binder_ring_copy_head(ring, out_txn, payload_buf, payload_cap);
    if (rc < 0) {
        return rc;
    }

    ring->head = (ring->head + 1U) % BINDER_QUEUE_CAPACITY;
    ring->count--;
    return 0;
}

int android_binder_cancel_transactions_by_sender(uint32_t sender_pid,
                                                 uint32_t sender_sid,
                                                 uint32_t* out_cancelled) {
    android_binder_dist_ensure_init();

    if (sender_pid == 0U) {
        return ANDROID_BINDER_ERR_INVALID_PARAM;
    }

    uint32_t cancelled = 0U;
    for (size_t core = 0; core < BINDER_MAX_CORES; core++) {
        bh_binder_core_ring_t* ring = &g_binder_tx_rings[core];
        uint32_t original = ring->count;
        uint32_t kept = 0U;
        for (uint32_t i = 0; i < original; i++) {
            uint32_t idx = (ring->head + i) % BINDER_QUEUE_CAPACITY;
            const android_binder_transaction_t* txn = &ring->queue[idx].txn;
            if (txn->sender_pid == sender_pid &&
                txn->sender_sid == sender_sid) {
                cancelled++;
                continue;
            }
            if (kept != i) {
                uint32_t dst = (ring->head + kept) % BINDER_QUEUE_CAPACITY;
                ring->queue[dst] = ring->queue[idx];
            }
            kept++;
        }
        ring->count = kept;
        ring->tail = (ring->head + kept) % BINDER_QUEUE_CAPACITY;
    }

    if (cancelled > 0U) {
        binder_counter_add(&g_binder_diag.transactions_cancelled_on_context_exit,
                           cancelled);
        binder_counter_add(&g_binder_diag.pending_tx_cancelled_on_destroy,
                           cancelled);
    }
    if (out_cancelled) {
        *out_cancelled = cancelled;
    }
    return 0;
}

int android_binder_death_notification_pop(android_binder_death_notification_t* out) {
    if (!out) {
        return ANDROID_BINDER_ERR_INVALID_PARAM;
    }

    android_binder_dist_ensure_init();

    if (g_binder_notif_count == 0U) {
        return ANDROID_BINDER_ERR_EMPTY;
    }

    out->handle = g_binder_notifications[g_binder_notif_head].handle;
    out->cookie = g_binder_notifications[g_binder_notif_head].cookie;
    g_binder_notif_head = (g_binder_notif_head + 1U) % BINDER_MAX_DEATH_NOTIFICATIONS;
    g_binder_notif_count--;
    return 0;
}

void android_binder_get_diagnostics(android_binder_diagnostics_t* out) {
    if (!out) {
        return;
    }

    android_binder_dist_ensure_init();

    *out = g_binder_diag;
    uint32_t tx_depth = 0U;
    uint32_t reply_depth = 0U;
    for (size_t core = 0; core < BINDER_MAX_CORES; core++) {
        tx_depth += g_binder_tx_rings[core].count;
        reply_depth += g_binder_reply_rings[core].count;
    }
    out->queue_depth_tx = tx_depth;
    out->queue_depth_reply = reply_depth;
}

void android_binder_dist_reset(void) {
    g_binder_dist_initialized = 0;
    android_binder_dist_ensure_init();
}
