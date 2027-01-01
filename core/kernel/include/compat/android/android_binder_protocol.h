#ifndef BHARAT_ANDROID_BINDER_PROTOCOL_H
#define BHARAT_ANDROID_BINDER_PROTOCOL_H

#include "compat/android/android_binder_dist.h"
#include "compat/android/android_security.h"

/*
 * Bounded Android Binder IOCTL protocol engine (BH-ANDROID-P1-007B/007C/007D).
 *
 * This layer decodes a small, explicit subset of the Binder UAPI command
 * stream and translates it into the hardened distributed Binder core in
 * android_binder_dist.c. It is host-testable: the caller supplies trusted
 * caller identity, an ABI layout selector, and user-copy callbacks.
 *
 * Identity fields in the request stream are never trusted. They come from the
 * trusted adapter through android_binder_protocol_config_t. Host test
 * identities are fixtures, not production-authenticated identities.
 *
 * Context lifetime (BH-ANDROID-P1-007C):
 * - A context is registered in a bounded global table at init and gets a
 *   generation-checked context identity.
 * - Global deferred state refers to a context by identity token, never by a
 *   raw pointer. A closed or reused context rejects stale identities.
 * - Callers must serialize operations on one context. Concurrent API calls
 *   are additionally guarded by a bounded non-blocking protocol try-lock; a
 *   caller that collides receives ANDROID_BINDER_PROTO_ERR_BUSY. This is a
 *   host-testable serialization contract, not a production SMP lock claim.
 */

/* Supported emulated userspace ABIs (little-endian Binder UAPI layouts). */
typedef enum {
    ANDROID_BINDER_ABI_X86_64 = 0,
    ANDROID_BINDER_ABI_ARM64 = 1,
    ANDROID_BINDER_ABI_RISCV64 = 2,
    ANDROID_BINDER_ABI_ARM32 = 3,
    ANDROID_BINDER_ABI_RISCV32 = 4,
    ANDROID_BINDER_ABI_MAX = 5
} android_binder_abi_t;

/* Separate Binder device domains. Each has its own context manager slot. */
#define ANDROID_BINDER_DOMAIN_BINDER     0U
#define ANDROID_BINDER_DOMAIN_HWBINDER   1U
#define ANDROID_BINDER_DOMAIN_VNDBINDER  2U
#define ANDROID_BINDER_DOMAIN_MAX        3U

/* Bounded protocol limits. */
#define ANDROID_BINDER_PROTO_MAX_BUFFER                 2048U
#define ANDROID_BINDER_PROTO_MAX_HANDLES                32U
#define ANDROID_BINDER_PROTO_MAX_PENDING_CALLS          32U
#define ANDROID_BINDER_PROTO_MAX_REPLY_STACK             8U
#define ANDROID_BINDER_PROTO_MAX_PENDING_REPLIES         8U
#define ANDROID_BINDER_PROTO_MAX_PENDING_COMPLETIONS    64U
#define ANDROID_BINDER_PROTO_MAX_THREADS                64U
#define ANDROID_BINDER_PROTO_MAX_SERVICE_DOMAINS        64U
#define ANDROID_BINDER_PROTO_MAX_WRITE_COMMANDS         32U
#define ANDROID_BINDER_PROTO_MAX_CONTEXTS               32U
#define ANDROID_BINDER_PROTO_MAX_THREAD_RECORDS          8U
#define ANDROID_BINDER_PROTO_MAX_PENDING_FAILURES        8U
#define ANDROID_BINDER_PROTO_MAX_OBJECTS                 32U
#define ANDROID_BINDER_PROTO_MAX_BUFFERS                 32U
#define ANDROID_BINDER_PROTO_MAX_TXN_OBJECTS             8U
#define ANDROID_BINDER_PROTO_MAX_READ_BUFFERS            \
    (ANDROID_BINDER_PROTO_MAX_PENDING_REPLIES + 1U)

/* Primary thread identity used by the single-thread API entry points. */
#define ANDROID_BINDER_PROTO_PRIMARY_THREAD_ID           1U

/* Protocol error codes (distinct from core status codes and Linux errno). */
#define ANDROID_BINDER_PROTO_OK                       0
#define ANDROID_BINDER_PROTO_ERR_INVALID_PARAM       (-1)
#define ANDROID_BINDER_PROTO_ERR_BAD_COMMAND         (-2)
#define ANDROID_BINDER_PROTO_ERR_UNSUPPORTED         (-3)
#define ANDROID_BINDER_PROTO_ERR_TRUNCATED           (-4)
#define ANDROID_BINDER_PROTO_ERR_OVERFLOW            (-5)
#define ANDROID_BINDER_PROTO_ERR_FAULT               (-6)
#define ANDROID_BINDER_PROTO_ERR_NO_SPACE            (-7)
#define ANDROID_BINDER_PROTO_ERR_QUEUE_FULL          (-8)
#define ANDROID_BINDER_PROTO_ERR_BAD_HANDLE          (-9)
#define ANDROID_BINDER_PROTO_ERR_STALE_HANDLE       (-10)
#define ANDROID_BINDER_PROTO_ERR_DOMAIN             (-11)
#define ANDROID_BINDER_PROTO_ERR_ACCESS_DENIED      (-12)
#define ANDROID_BINDER_PROTO_ERR_BUSY               (-13)
#define ANDROID_BINDER_PROTO_ERR_NO_PENDING_CALL    (-14)
#define ANDROID_BINDER_PROTO_ERR_MALFORMED          (-15)
#define ANDROID_BINDER_PROTO_ERR_THREAD_EXIT        (-16)
#define ANDROID_BINDER_PROTO_ERR_OUTPUT_FULL        (-17)
#define ANDROID_BINDER_PROTO_ERR_BAD_ABI            (-18)
#define ANDROID_BINDER_PROTO_ERR_BAD_DOMAIN         (-19)
#define ANDROID_BINDER_PROTO_ERR_PAYLOAD_LIMIT      (-20)
#define ANDROID_BINDER_PROTO_ERR_INVALID_PAYLOAD    (-21)
#define ANDROID_BINDER_PROTO_ERR_CORE               (-22)
#define ANDROID_BINDER_PROTO_ERR_LIMIT              (-23)
#define ANDROID_BINDER_PROTO_ERR_NOT_CONFIGURED     (-24)
#define ANDROID_BINDER_PROTO_ERR_STALE_CONTEXT      (-25)
#define ANDROID_BINDER_PROTO_ERR_STALE_OBJECT       (-26)
#define ANDROID_BINDER_PROTO_ERR_REF_OVERFLOW       (-27)
#define ANDROID_BINDER_PROTO_ERR_REF_UNDERFLOW      (-28)
#define ANDROID_BINDER_PROTO_ERR_BAD_BUFFER         (-29)
#define ANDROID_BINDER_PROTO_ERR_LOOPER_STATE       (-30)

/* Authoritative Binder UAPI ioctl command numbers (32-bit and 64-bit ABIs). */
#define ANDROID_BINDER_CMD_WRITE_READ_64         0xc0306201UL
#define ANDROID_BINDER_CMD_WRITE_READ_32         0xc0186201UL
#define ANDROID_BINDER_CMD_SET_IDLE_TIMEOUT      0x40086203UL
#define ANDROID_BINDER_CMD_SET_MAX_THREADS       0x40046205UL
#define ANDROID_BINDER_CMD_SET_IDLE_PRIORITY     0x40046206UL
#define ANDROID_BINDER_CMD_SET_CONTEXT_MGR       0x40046207UL
#define ANDROID_BINDER_CMD_THREAD_EXIT           0x40046208UL
#define ANDROID_BINDER_CMD_VERSION               0xc0046209UL

/* Authoritative Binder UAPI wire command numbers for supported commands. */
#define ANDROID_BINDER_BC_TRANSACTION_64         0x40406300U
#define ANDROID_BINDER_BC_TRANSACTION_32         0x40286300U
#define ANDROID_BINDER_BC_REPLY_64               0x40406301U
#define ANDROID_BINDER_BC_REPLY_32               0x40286301U
#define ANDROID_BINDER_BR_TRANSACTION_64         0x80407202U
#define ANDROID_BINDER_BR_TRANSACTION_32         0x80287202U
#define ANDROID_BINDER_BR_REPLY_64               0x80407203U
#define ANDROID_BINDER_BR_REPLY_32               0x80287203U
#define ANDROID_BINDER_BR_DEAD_REPLY             0x00007204U
#define ANDROID_BINDER_BR_FAILED_REPLY           0x00007205U
#define ANDROID_BINDER_BC_ACQUIRE_RESULT_64      0x40046302U
#define ANDROID_BINDER_BC_FREE_BUFFER_64          0x40086303U
#define ANDROID_BINDER_BC_FREE_BUFFER_32          0x40046303U
#define ANDROID_BINDER_BC_INCREFS                 0x40046304U
#define ANDROID_BINDER_BC_ACQUIRE                 0x40046305U
#define ANDROID_BINDER_BC_RELEASE                 0x40046306U
#define ANDROID_BINDER_BC_DECREFS                 0x40046307U
#define ANDROID_BINDER_BC_REGISTER_LOOPER         0x0000630bU
#define ANDROID_BINDER_BC_ENTER_LOOPER            0x0000630cU
#define ANDROID_BINDER_BC_EXIT_LOOPER             0x0000630dU
#define ANDROID_BINDER_BR_TRANSACTION_COMPLETE   0x00007206U
#define ANDROID_BINDER_TRANSACTION_TF_ONE_WAY    0x01U

/* Authoritative flattened Binder object types (UAPI B_PACK_CHARS). */
#define ANDROID_BINDER_TYPE_BINDER                0x73622a85U
#define ANDROID_BINDER_TYPE_WEAK_BINDER           0x77622a85U
#define ANDROID_BINDER_TYPE_HANDLE                0x73682a85U
#define ANDROID_BINDER_TYPE_WEAK_HANDLE           0x77682a85U
#define ANDROID_BINDER_TYPE_FD                    0x66642a85U
#define ANDROID_BINDER_TYPE_FDA                   0x66646185U
#define ANDROID_BINDER_TYPE_PTR                   0x70742a85U
#define ANDROID_BINDER_FLAT_OBJECT_SIZE_64        24U
#define ANDROID_BINDER_FLAT_OBJECT_SIZE_32        16U

/* Authoritative struct sizes used by the wire decoder. */
#define ANDROID_BINDER_BWR_SIZE_64               48U
#define ANDROID_BINDER_BWR_SIZE_32               24U
#define ANDROID_BINDER_TXN_SIZE_64               64U
#define ANDROID_BINDER_TXN_SIZE_32               40U
#define ANDROID_BINDER_VERSION_SIZE_UAPI         4U

/* Current Binder protocol version reported by BINDER_VERSION. */
#define ANDROID_BINDER_PROTO_VERSION_64          8
#define ANDROID_BINDER_PROTO_VERSION_32          7

typedef int (*android_binder_copy_from_user_fn)(void* user, void* dst,
                                                uint64_t user_addr, size_t size);
typedef int (*android_binder_copy_to_user_fn)(void* user, uint64_t user_addr,
                                              const void* src, size_t size);

typedef struct {
    android_binder_copy_from_user_fn from_user;
    android_binder_copy_to_user_fn to_user;
    void* user;
} android_binder_copy_ops_t;

typedef struct {
    android_binder_abi_t abi;
    uint32_t domain;
    android_sec_sid_t caller_sid;
    uint32_t caller_pid;
    uint32_t caller_euid;
    uint32_t home_core;
    android_binder_copy_ops_t copy;
} android_binder_protocol_config_t;

typedef struct {
    uint32_t wire_handle;
    android_binder_handle_t core_handle;
    uint32_t object_id;
    uint32_t strong_refs;
    uint32_t weak_refs;
    uint32_t domain;
    int in_use;
    int dead;
} android_binder_protocol_handle_t;

typedef struct {
    android_binder_transaction_t txn;
    uint8_t payload[ANDROID_BINDER_INLINE_PAYLOAD_MAX];
    uint32_t object_offsets_count;
    uint32_t object_offsets[ANDROID_BINDER_PROTO_MAX_TXN_OBJECTS];
} android_binder_protocol_reply_entry_t;

#define ANDROID_BINDER_PROTO_LOOPER_NONE       0U
#define ANDROID_BINDER_PROTO_LOOPER_REGISTERED 1U
#define ANDROID_BINDER_PROTO_LOOPER_ENTERED    2U
#define ANDROID_BINDER_PROTO_LOOPER_EXITED     3U

typedef struct {
    int in_use;
    uint32_t thread_id;
    uint32_t looper_state;
    int exited;
} android_binder_protocol_thread_t;

struct android_binder_protocol;

typedef struct {
    uint32_t client_context_id;
    uint32_t call_token;
    uint32_t thread_id;
    int active;
} android_binder_protocol_reply_frame_t;

typedef struct {
    uint32_t ioctls_total;
    uint32_t write_reads;
    uint32_t transactions_sent;
    uint32_t replies_sent;
    uint32_t transactions_delivered;
    uint32_t replies_delivered;
    uint32_t completions_emitted;
    uint32_t malformed_rejections;
    uint32_t unsupported_rejections;
    uint32_t fault_rejections;
    uint32_t output_full_rejections;
    uint32_t queue_full_rejections;
    uint32_t bad_handle_rejections;
    uint32_t stale_handle_rejections;
    uint32_t domain_rejections;
    uint32_t access_denied_rejections;
    uint32_t context_mgr_rejections;
    uint32_t payload_limit_rejections;
    uint32_t footprint_limit_rejections;
    uint32_t user_copy_failures;
    uint32_t payload_copy_bytes;
    uint32_t abi32_requests;
    uint32_t abi64_requests;
    uint32_t pending_completions;
    uint32_t pending_replies;
    uint32_t reply_stack_depth;
    /* BH-ANDROID-P1-007C lifecycle and concurrency counters. */
    uint32_t context_closes;
    uint32_t process_exits;
    uint32_t stale_context_rejections;
    uint32_t context_limit_rejections;
    uint32_t thread_registrations;
    uint32_t thread_exits;
    uint32_t thread_limit_rejections;
    uint32_t pending_calls_cancelled;
    uint32_t pending_replies_cancelled;
    uint32_t dead_replies_delivered;
    uint32_t failed_replies_delivered;
    uint32_t failure_delivery_dropped;
    uint32_t late_replies_rejected;
    uint32_t duplicate_replies_rejected;
    uint32_t busy_rejections;
    uint32_t active_threads;
    uint32_t active_contexts;
    /* BH-ANDROID-P1-007D object, buffer and looper counters. */
    uint32_t objects_registered;
    uint32_t objects_destroyed;
    uint32_t object_limit_rejections;
    uint32_t object_ref_acquires;
    uint32_t object_ref_releases;
    uint32_t object_ref_overflow_rejections;
    uint32_t object_ref_underflow_rejections;
    uint32_t stale_object_rejections;
    uint32_t unauthorized_ref_rejections;
    uint32_t object_translations;
    uint32_t object_translation_rejections;
    uint32_t buffers_allocated;
    uint32_t buffers_freed;
    uint32_t buffer_release_rejections;
    uint32_t buffer_unauthorized_releases;
    uint32_t buffer_limit_rejections;
    uint32_t buffers_released_on_context_exit;
    uint32_t looper_registrations;
    uint32_t looper_entries;
    uint32_t looper_exits;
    uint32_t looper_rejections;
    uint32_t active_objects;
    uint32_t active_buffers;
    uint32_t active_strong_refs;
    uint32_t active_weak_refs;
    uint32_t active_loopers;
} android_binder_protocol_diagnostics_t;

typedef struct android_binder_protocol {
    uint32_t magic;
    uint32_t context_id;
    uint32_t context_generation;
    uint32_t registry_slot;
    int closed;
    int process_exited;

    android_binder_abi_t abi;
    uint32_t domain;
    android_sec_sid_t caller_sid;
    uint32_t caller_pid;
    uint32_t caller_euid;
    uint32_t home_core;
    android_binder_copy_ops_t copy;

    uint32_t max_threads;
    int is_context_manager;
    int has_service;
    android_binder_handle_t self_handle;
    uint32_t self_object_id;

    android_binder_protocol_handle_t handles[ANDROID_BINDER_PROTO_MAX_HANDLES];
    android_binder_protocol_reply_entry_t replies[ANDROID_BINDER_PROTO_MAX_PENDING_REPLIES];
    uint32_t reply_head;
    uint32_t reply_tail;
    uint32_t reply_count;

    android_binder_protocol_reply_frame_t reply_stack[ANDROID_BINDER_PROTO_MAX_REPLY_STACK];
    uint32_t reply_stack_count;
    uint32_t pending_completions;
    uint32_t pending_dead_replies;
    uint32_t pending_failed_replies;

    android_binder_protocol_thread_t threads[ANDROID_BINDER_PROTO_MAX_THREAD_RECORDS];

    uint8_t write_buf[ANDROID_BINDER_PROTO_MAX_BUFFER];
    uint8_t read_buf[ANDROID_BINDER_PROTO_MAX_BUFFER];

    android_binder_protocol_diagnostics_t diag;
} android_binder_protocol_t;

/**
 * @brief Initialize a bounded Binder protocol context with trusted identity.
 */
int android_binder_protocol_init(android_binder_protocol_t* ctx,
                                 const android_binder_protocol_config_t* cfg);

/**
 * @brief Dispatch one Binder ioctl for the primary thread of this context.
 */
int android_binder_protocol_ioctl(android_binder_protocol_t* ctx,
                                  uint64_t cmd, uint64_t arg);

/**
 * @brief Dispatch one Binder ioctl for an explicit registered thread.
 */
int android_binder_protocol_ioctl_thread(android_binder_protocol_t* ctx,
                                         uint32_t thread_id,
                                         uint64_t cmd, uint64_t arg);

/**
 * @brief Register a bounded worker thread identity in this context.
 */
int android_binder_protocol_thread_register(android_binder_protocol_t* ctx,
                                            uint32_t thread_id,
                                            uint32_t* out_token);

/**
 * @brief Exit one worker thread and cancel reply frames owned by it.
 */
int android_binder_protocol_thread_exit(android_binder_protocol_t* ctx,
                                        uint32_t thread_id);

/**
 * @brief Shut down and destroy a context. Repeated calls are idempotent.
 */
int android_binder_protocol_close(android_binder_protocol_t* ctx);

/**
 * @brief Alias of android_binder_protocol_close().
 */
int android_binder_protocol_destroy(android_binder_protocol_t* ctx);

/**
 * @brief Notify that the process owning this context exited.
 */
int android_binder_protocol_process_exit(android_binder_protocol_t* ctx);

/**
 * @brief Close all active contexts whose trusted fixture PID matches pid.
 *
 * Returns the number of contexts closed, or a negative protocol error.
 */
int android_binder_protocol_notify_process_exit(uint32_t pid);

/**
 * @brief Check whether a context pointer still refers to an active context.
 */
int android_binder_protocol_is_active(const android_binder_protocol_t* ctx);

/**
 * @brief Return this context's generation-checked identity, or 0.
 */
uint32_t android_binder_protocol_context_id(const android_binder_protocol_t* ctx);

/**
 * @brief Look up an active context by identity token, or NULL.
 */
android_binder_protocol_t* android_binder_protocol_context_lookup(uint32_t context_id);

/**
 * @brief Return the number of active protocol contexts.
 */
uint32_t android_binder_protocol_active_context_count(void);

/**
 * @brief Bind a wire handle to a validated core Binder handle in this domain.
 */
int android_binder_protocol_bind_handle(android_binder_protocol_t* ctx,
                                        uint32_t wire_handle,
                                        const android_binder_handle_t* core_handle);

/**
 * @brief Register a local Binder object owned by this context.
 *
 * Returns a generation-checked object token. The token is an opaque identity,
 * not a raw user pointer.
 */
int android_binder_protocol_register_object(android_binder_protocol_t* ctx,
                                            const android_binder_handle_t* core_handle,
                                            uint32_t* out_object_id);

/**
 * @brief Destroy a local object owned by this context.
 *
 * Invalidates all handles that refer to the object and fails pending calls
 * targeted at its service.
 */
int android_binder_protocol_destroy_object(android_binder_protocol_t* ctx,
                                           uint32_t object_id);

/**
 * @brief Query live object ownership and reference totals.
 */
int android_binder_protocol_object_query(uint32_t object_id,
                                         uint32_t* out_owner_context_id,
                                         uint32_t* out_strong_refs,
                                         uint32_t* out_weak_refs);

/**
 * @brief Query a context-local handle's object and reference counts.
 */
int android_binder_protocol_handle_query(android_binder_protocol_t* ctx,
                                         uint32_t wire_handle,
                                         uint32_t* out_object_id,
                                         uint32_t* out_strong_refs,
                                         uint32_t* out_weak_refs);

/**
 * @brief Query a thread's bounded looper state.
 */
int android_binder_protocol_thread_state(android_binder_protocol_t* ctx,
                                         uint32_t thread_id,
                                         uint32_t* out_state);

/**
 * @brief Configure the service node that this context receives transactions for.
 *
 * Creates or attaches the local object for this service handle. Destruction of
 * an object is limited to the context that owns it.
 */
int android_binder_protocol_set_service(android_binder_protocol_t* ctx,
                                        const android_binder_handle_t* service_handle);

/**
 * @brief Snapshot protocol diagnostics for a context.
 */
void android_binder_get_protocol_diagnostics(const android_binder_protocol_t* ctx,
                                             android_binder_protocol_diagnostics_t* out);

/**
 * @brief Clear global protocol tables (pending calls, service domains, managers).
 */
void android_binder_protocol_reset(void);

/**
 * @brief Notify the protocol layer that a service node was destroyed.
 */
void android_binder_protocol_notify_service_destroyed(uint32_t service_id);

/**
 * @brief Bytes of static mutable storage used by the protocol engine itself.
 */
uint32_t android_binder_protocol_static_state_bytes(void);

#endif /* BHARAT_ANDROID_BINDER_PROTOCOL_H */
