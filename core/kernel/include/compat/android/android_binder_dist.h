#ifndef BHARAT_ANDROID_BINDER_DIST_H
#define BHARAT_ANDROID_BINDER_DIST_H

#include "android_personality.h"

/*
 * Distributed Binder host-side compatibility limits and status codes.
 *
 * PID and SID fields in the transaction/handle structs are caller-supplied
 * compatibility metadata. They are checked against the local security policy
 * but are NOT authenticated production identity.
 */
#define ANDROID_BINDER_MAX_CORES                 8U
#define ANDROID_BINDER_QUEUE_CAPACITY            32U
#define ANDROID_BINDER_INLINE_PAYLOAD_MAX        128U
#define ANDROID_BINDER_MAX_REFS_PER_NODE      1024U

#define ANDROID_BINDER_RIGHT_READ               0x1U
#define ANDROID_BINDER_RIGHT_WRITE              0x2U
#define ANDROID_BINDER_RIGHT_CALL               0x4U
#define ANDROID_BINDER_RIGHT_MASK               0x7U

#define ANDROID_BINDER_ERR_INVALID_PARAM       (-1)
#define ANDROID_BINDER_ERR_NOT_FOUND           (-2)
#define ANDROID_BINDER_ERR_STALE_HANDLE        (-3)
#define ANDROID_BINDER_ERR_ACCESS_DENIED       (-4)
#define ANDROID_BINDER_ERR_INVALID_PAYLOAD     (-5)
#define ANDROID_BINDER_ERR_QUEUE_FULL          (-6)
#define ANDROID_BINDER_ERR_INVALID_CORE        (-7)
#define ANDROID_BINDER_ERR_DUPLICATE           (-8)
#define ANDROID_BINDER_ERR_MALFORMED           (-9)
#define ANDROID_BINDER_ERR_REF_OVERFLOW       (-10)
#define ANDROID_BINDER_ERR_NO_SPACE           (-11)
#define ANDROID_BINDER_ERR_UNSUPPORTED        (-12)
#define ANDROID_BINDER_ERR_EMPTY              (-13)
#define ANDROID_BINDER_ERR_GEN_EXHAUSTED      (-17)

/*
 * Phase 2: Distributed Binder Skeleton
 *
 * Defines the Binder object ID / handle format, local binder endpoint abstraction,
 * cross-core transport, transaction packet types, reply contracts, and priority
 * propagation metadata.
 *
 * In Bharat-OS, Binder is NOT a monolithic driver. It is a distributed fabric
 * connecting per-core endpoint shards.
 */

// Handles are not raw pointers; they encode routing metadata
typedef struct {
    uint32_t service_id;
    uint32_t home_core;
    uint32_t generation;
    uint32_t rights_flags;
} android_binder_handle_t;

// Transaction Priority Metadata
typedef struct {
    uint32_t caller_priority;
    uint32_t caller_scheduling_class;
    int has_priority_inheritance;
} android_binder_priority_t;

// Transaction Types
typedef enum {
    BINDER_TRANS_SYNC = 1,
    BINDER_TRANS_ASYNC = 2,
    BINDER_REPLY_SYNC = 3,
    BINDER_NODE_DEATH_NOTIFY = 4
} android_binder_msg_type_t;

// Transaction Packet format (Distributed)
typedef struct {
    android_binder_msg_type_t type;
    android_binder_handle_t target;
    android_binder_priority_t priority;

    uint32_t code;
    uint32_t flags;

    // SELinux and Process Identity
    uint32_t sender_euid;
    uint32_t sender_pid;
    uint32_t sender_sid;

    // Payload (mapped via shared capability regions, not copied if large)
    void* payload_ptr;
    uint32_t payload_size;
} android_binder_transaction_t;

// Local Endpoint Abstraction (Per-Core Worker Pool)
typedef struct {
    uint32_t local_node_id;
    uint32_t core_id;

    // Fast-path capability queues for incoming/outgoing transactions
    void* rx_ring;
    void* tx_ring;

    // Wait queues for local worker threads sleeping on /dev/binder equivalent
    void* local_worker_queue;
} android_binder_endpoint_t;

// Bounded host-side death-notification delivery record.
typedef struct {
    android_binder_handle_t handle;
    void* cookie;
} android_binder_death_notification_t;

// Bounded diagnostic counters for the simulated Binder subsystem.
typedef struct {
    uint32_t transactions_accepted;
    uint32_t transactions_rejected;
    uint32_t replies_accepted;
    uint32_t replies_rejected;
    uint32_t tx_queue_full_rejections;
    uint32_t reply_queue_full_rejections;
    uint32_t stale_handle_rejections;
    uint32_t access_denied_rejections;
    uint32_t malformed_rejections;
    uint32_t invalid_payload_rejections;
    uint32_t invalid_core_rejections;
    uint32_t duplicate_registration_rejections;
    uint32_t duplicate_reference_accepts;
    uint32_t refcount_overflow_rejections;
    uint32_t generation_exhausted_rejections;
    uint32_t nodes_registered;
    uint32_t nodes_destroyed;
    uint32_t pending_tx_cancelled_on_destroy;
    uint32_t pending_reply_cancelled_on_destroy;
    uint32_t death_watchers_registered;
    uint32_t death_notifications_delivered;
    uint32_t death_notifications_dropped;
    uint32_t payload_copies;
    uint32_t payload_copy_bytes;
    uint32_t queue_depth_tx;
    uint32_t queue_depth_reply;
    uint32_t transactions_cancelled_on_context_exit;
} android_binder_diagnostics_t;

/**
 * @brief Initialize the distributed Binder subsystem on the current core.
 */
int android_binder_dist_init_core(android_binder_endpoint_t* endpoint, uint32_t core_id);

/**
 * @brief Send a Binder transaction across the distributed fabric.
 * Translates the handle to a home_core and uses Inter-Core Communication (ICC).
 */
int android_binder_transact(android_binder_transaction_t* txn);

/**
 * @brief Synchronous Reply Path.
 * Returns the result of a synchronous transaction back to the waiting caller core.
 */
int android_binder_reply(android_binder_transaction_t* reply_txn);

/**
 * @brief Register a death notification for a remote Binder handle.
 */
int android_binder_link_to_death(android_binder_handle_t handle, void* cookie);

/**
 * @brief Register a Binder service node on the local home core.
 */
int android_binder_node_register(uint32_t service_id, uint32_t home_core, uint32_t owner_pid, uint32_t owner_sid, android_binder_handle_t* out_handle);

/**
 * @brief Destroy a Binder service node, triggering death notifications.
 */
int android_binder_node_destroy(uint32_t service_id);

/**
 * @brief Remove the next queued transaction or reply for a core.
 *
 * Payload bytes are copied into the caller buffer. Transfers larger than
 * ANDROID_BINDER_INLINE_PAYLOAD_MAX are rejected at submission time.
 */
int android_binder_dequeue(uint32_t core_id, int is_reply,
                           android_binder_transaction_t* out_txn,
                           void* payload_buf, uint32_t payload_cap);

/**
 * @brief Inspect the next queued transaction or reply without removing it.
 *
 * Used by the protocol layer so a failed user-copy out does not lose a
 * pending transaction. The entry stays queued until android_binder_dequeue().
 */
int android_binder_peek(uint32_t core_id, int is_reply,
                        android_binder_transaction_t* out_txn,
                        void* payload_buf, uint32_t payload_cap);

/**
 * @brief Cancel queued transactions sent by an exited client context.
 *
 * Matches the sender PID and SID metadata on queued transactions and purges
 * them from all core transaction rings. Replies are owned by the protocol
 * layer and are not touched here. Returns 0 or a core status code.
 */
int android_binder_cancel_transactions_by_sender(uint32_t sender_pid,
                                                 uint32_t sender_sid,
                                                 uint32_t* out_cancelled);

/**
 * @brief Pop one bounded host-side death notification, if present.
 */
int android_binder_death_notification_pop(android_binder_death_notification_t* out);

/**
 * @brief Snapshot bounded diagnostic counters.
 */
void android_binder_get_diagnostics(android_binder_diagnostics_t* out);

/**
 * @brief Reset all simulated Binder state and counters for host tests.
 */
void android_binder_dist_reset(void);

#endif // BHARAT_ANDROID_BINDER_DIST_H
