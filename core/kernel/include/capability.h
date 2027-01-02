#ifndef BHARAT_CAPABILITY_H
#define BHARAT_CAPABILITY_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "spinlock.h"
#include "kernel/status.h"
#include <bharat/kernel/ds/bh_id_allocator.h>

struct bh_thread;
typedef struct bh_thread bh_thread_t;
struct bh_process;
typedef struct bh_process bh_process_t;
typedef uint64_t phys_addr_t;

#define BH_CAP_SLOT_MASK        0xFFFFU
#define BH_CAP_GEN_SHIFT        16U
#define BH_CAP_GEN_MASK         0xFFFF0000U
#define BH_CAP_HANDLE_GEN_MASK  (BH_CAP_GEN_MASK >> BH_CAP_GEN_SHIFT)

static inline uint32_t bh_cap_index(uint32_t cap_id) {
    return cap_id & BH_CAP_SLOT_MASK;
}

static inline uint32_t bh_cap_generation(uint32_t cap_id) {
    return cap_id >> BH_CAP_GEN_SHIFT;
}

static inline bool bh_cap_is_valid_encoding(uint32_t cap_id) {
    return cap_id != 0 && bh_cap_generation(cap_id) != 0;
}

/* The generation of an entry when it is filled or freed. An entry counts in 32 bits, which
 * locators compare in full. A handle has room for the low 16 only, where 0 means no handle, so
 * that value is left out. A handle comes back after its slot was used 65,535 times. */
static inline uint32_t bh_cap_generation_next(uint32_t entry_generation) {
    const uint32_t next = entry_generation + 1U;
    return (next & BH_CAP_HANDLE_GEN_MASK) != 0U ? next : next + 1U;
}

/* Generation-zero acceptance is isolated to explicitly compiled compatibility tests. */
static inline bool bh_cap_generation_matches(uint32_t entry_generation,
                                             uint32_t handle_generation) {
    entry_generation &= BH_CAP_HANDLE_GEN_MASK;
#if defined(BHARAT_ENABLE_LEGACY_CAP_TESTS) && BHARAT_ENABLE_LEGACY_CAP_TESTS
    return handle_generation == 0U || handle_generation == entry_generation;
#else
    return handle_generation != 0U && handle_generation == entry_generation;
#endif
}



typedef enum {
    CAP_TYPE_NONE = 0,
    CAP_TYPE_ENDPOINT = 1,
    CAP_TYPE_MEMORY = 2,
    CAP_TYPE_SCHED = 3,
    CAP_TYPE_PROCESS = 4,
    CAP_TYPE_CRYPTO_ENDPOINT = 5,
    CAP_TYPE_CRYPTO_DEVICE = 6,
    CAP_TYPE_CRYPTO_KEY = 7,
    CAP_TYPE_RNG = 8,
    CAP_TYPE_SEALER = 9,
    CAP_TYPE_NETDEV = 10,
    CAP_TYPE_NET_QUEUE = 11,
    CAP_TYPE_NET_BUFFER = 12,
    CAP_TYPE_IMPORTED_PROXY = 13, // Remote/delegated capability on wire

    // Accelerator and DMA types
    CAP_TYPE_ACCEL_DEVICE = 14,
    CAP_TYPE_ACCEL_QUEUE = 15,
    CAP_TYPE_ACCEL_BUFFER = 16,
    CAP_TYPE_ACCEL_TELEMETRY = 17,
    CAP_TYPE_ACCEL_ADMIN = 18,
    CAP_TYPE_DMA_DOMAIN = 19,
    CAP_TYPE_DMA_GRANT = 20,
    CAP_TYPE_THREAD = 21,
    CAP_TYPE_HMEM = 22,
    CAP_TYPE_BOOTSTRAP = 23,
    CAP_TYPE_VM_SPACE = 24,
    CAP_TYPE_EXECUTABLE = 25, // object_ref is an executable_image_t
} cap_type_t;

typedef uint64_t cap_rights_mask_t;

// Keep enum for symbolic names/indices, but avoid relying on its underlying size
typedef enum {
    CAP_RIGHT_BIT_ENDPOINT_SEND        = 0,
    CAP_RIGHT_BIT_ENDPOINT_RECEIVE     = 1,
    CAP_RIGHT_BIT_MEMORY_MAP           = 2,
    CAP_RIGHT_BIT_MEMORY_UNMAP         = 3,
    CAP_RIGHT_BIT_MEMORY_SHARE         = 4,
    CAP_RIGHT_BIT_DMA_MAP              = 5,
    CAP_RIGHT_BIT_SCHEDULE             = 6,
    CAP_RIGHT_BIT_DELEGATE             = 7,
    CAP_RIGHT_BIT_CRYPT_USE            = 8,
    CAP_RIGHT_BIT_CRYPT_DERIVE         = 9,
    CAP_RIGHT_BIT_CRYPT_SIGN           = 10,
    CAP_RIGHT_BIT_CRYPT_DECRYPT        = 11,
    CAP_RIGHT_BIT_CRYPT_EXPORT_WRAPPED = 12,
    CAP_RIGHT_BIT_CRYPT_ADMIN          = 13,

    // Communication and RPC capability bits
    CAP_RIGHT_BIT_IPC_SEND             = 14,
    CAP_RIGHT_BIT_IPC_RECEIVE          = 15,
    CAP_RIGHT_BIT_URPC_CALL            = 16,
    CAP_RIGHT_BIT_URPC_REPLY           = 17,

    // Accelerator and DMA rights
    CAP_RIGHT_BIT_ENQUEUE              = 18,
    CAP_RIGHT_BIT_CANCEL               = 19,
    CAP_RIGHT_BIT_QUERY                = 20,
    CAP_RIGHT_BIT_BIND                 = 21,
    CAP_RIGHT_BIT_SYNC_CPU             = 22,
    CAP_RIGHT_BIT_SYNC_DEV             = 23,
    CAP_RIGHT_BIT_READ_STATS           = 24,
    CAP_RIGHT_BIT_READ_FAULTS          = 25,
    CAP_RIGHT_BIT_RESET                = 26,
    CAP_RIGHT_BIT_PARTITION            = 27,
    CAP_RIGHT_BIT_FW_LOAD              = 28,
    CAP_RIGHT_BIT_DERIVE               = 29,
    CAP_RIGHT_BIT_REVOKE               = 30,
    CAP_RIGHT_BIT_READ                 = 31,
    CAP_RIGHT_BIT_WRITE                = 32,
    CAP_RIGHT_BIT_EXECUTE              = 33,
    CAP_RIGHT_BIT_VMM_MANAGE           = 34,
    CAP_RIGHT_BIT_FAULT_DOMAIN_MANAGE  = 35,
    CAP_RIGHT_BIT_PROCESS_MANAGE       = 36,
    CAP_RIGHT_BIT_RESOURCE_ALLOC       = 37,
    CAP_RIGHT_BIT_HMEM_CREATE          = 38,
    CAP_RIGHT_BIT_HMEM_MAP_CPU         = 39,
    CAP_RIGHT_BIT_HMEM_MAP_DEVICE      = 40,
    CAP_RIGHT_BIT_HMEM_PIN             = 41,
    CAP_RIGHT_BIT_HMEM_SHARE           = 42,
    CAP_RIGHT_BIT_HMEM_MIGRATE         = 43,
    CAP_RIGHT_BIT_HMEM_QUERY           = 44,
    CAP_RIGHT_BIT_HMEM_DESTROY         = 45,
    CAP_RIGHT_BIT_ACCEL_SUBMIT         = 46,
    CAP_RIGHT_BIT_DEVICE_DMA           = 47,
    CAP_RIGHT_BIT_BOOTSTRAP_LAUNCH     = 48,
    CAP_RIGHT_BIT_BOOTSTRAP_BIND       = 49,
    CAP_RIGHT_BIT_BOOTSTRAP_WATCHDOG   = 50,
} cap_rights_t;

// Standardize capability right mask macros on uint64_t
#define CAP_RIGHT_NONE                 UINT64_C(0)
#define CAP_RIGHT_ENDPOINT_SEND        (UINT64_C(1) << CAP_RIGHT_BIT_ENDPOINT_SEND)
#define CAP_RIGHT_ENDPOINT_RECEIVE     (UINT64_C(1) << CAP_RIGHT_BIT_ENDPOINT_RECEIVE)
#define CAP_RIGHT_MEMORY_MAP           (UINT64_C(1) << CAP_RIGHT_BIT_MEMORY_MAP)
#define CAP_RIGHT_MEMORY_UNMAP         (UINT64_C(1) << CAP_RIGHT_BIT_MEMORY_UNMAP)
#define CAP_RIGHT_MEMORY_SHARE         (UINT64_C(1) << CAP_RIGHT_BIT_MEMORY_SHARE)
#define CAP_RIGHT_DMA_MAP              (UINT64_C(1) << CAP_RIGHT_BIT_DMA_MAP)
#define CAP_RIGHT_SCHEDULE             (UINT64_C(1) << CAP_RIGHT_BIT_SCHEDULE)
#define CAP_RIGHT_DELEGATE             (UINT64_C(1) << CAP_RIGHT_BIT_DELEGATE)
#define CAP_RIGHT_CRYPT_USE            (UINT64_C(1) << CAP_RIGHT_BIT_CRYPT_USE)
#define CAP_RIGHT_CRYPT_DERIVE         (UINT64_C(1) << CAP_RIGHT_BIT_CRYPT_DERIVE)
#define CAP_RIGHT_CRYPT_SIGN           (UINT64_C(1) << CAP_RIGHT_BIT_CRYPT_SIGN)
#define CAP_RIGHT_CRYPT_DECRYPT        (UINT64_C(1) << CAP_RIGHT_BIT_CRYPT_DECRYPT)
#define CAP_RIGHT_CRYPT_EXPORT_WRAPPED (UINT64_C(1) << CAP_RIGHT_BIT_CRYPT_EXPORT_WRAPPED)
#define CAP_RIGHT_CRYPT_ADMIN          (UINT64_C(1) << CAP_RIGHT_BIT_CRYPT_ADMIN)

#define CAP_RIGHT_IPC_SEND             (UINT64_C(1) << CAP_RIGHT_BIT_IPC_SEND)
#define CAP_RIGHT_IPC_RECEIVE          (UINT64_C(1) << CAP_RIGHT_BIT_IPC_RECEIVE)
#define CAP_RIGHT_URPC_CALL            (UINT64_C(1) << CAP_RIGHT_BIT_URPC_CALL)
#define CAP_RIGHT_URPC_REPLY           (UINT64_C(1) << CAP_RIGHT_BIT_URPC_REPLY)

#define CAP_RIGHT_ENQUEUE              (UINT64_C(1) << CAP_RIGHT_BIT_ENQUEUE)
#define CAP_RIGHT_CANCEL               (UINT64_C(1) << CAP_RIGHT_BIT_CANCEL)
#define CAP_RIGHT_QUERY                (UINT64_C(1) << CAP_RIGHT_BIT_QUERY)
#define CAP_RIGHT_BIND                 (UINT64_C(1) << CAP_RIGHT_BIT_BIND)
#define CAP_RIGHT_SYNC_CPU             (UINT64_C(1) << CAP_RIGHT_BIT_SYNC_CPU)
#define CAP_RIGHT_SYNC_DEV             (UINT64_C(1) << CAP_RIGHT_BIT_SYNC_DEV)
#define CAP_RIGHT_READ_STATS           (UINT64_C(1) << CAP_RIGHT_BIT_READ_STATS)
#define CAP_RIGHT_READ_FAULTS          (UINT64_C(1) << CAP_RIGHT_BIT_READ_FAULTS)
#define CAP_RIGHT_RESET                (UINT64_C(1) << CAP_RIGHT_BIT_RESET)
#define CAP_RIGHT_PARTITION            (UINT64_C(1) << CAP_RIGHT_BIT_PARTITION)
#define CAP_RIGHT_FW_LOAD              (UINT64_C(1) << CAP_RIGHT_BIT_FW_LOAD)
#define CAP_RIGHT_DERIVE               (UINT64_C(1) << CAP_RIGHT_BIT_DERIVE)
#define CAP_RIGHT_REVOKE               (UINT64_C(1) << CAP_RIGHT_BIT_REVOKE)
#define CAP_RIGHT_READ                 (UINT64_C(1) << CAP_RIGHT_BIT_READ)
#define CAP_RIGHT_WRITE                (UINT64_C(1) << CAP_RIGHT_BIT_WRITE)
#define CAP_RIGHT_EXECUTE              (UINT64_C(1) << CAP_RIGHT_BIT_EXECUTE)
#define CAP_RIGHT_VMM_MANAGE           (UINT64_C(1) << CAP_RIGHT_BIT_VMM_MANAGE)
#define CAP_RIGHT_FAULT_DOMAIN_MANAGE  (UINT64_C(1) << CAP_RIGHT_BIT_FAULT_DOMAIN_MANAGE)
#define CAP_RIGHT_PROCESS_MANAGE       (UINT64_C(1) << CAP_RIGHT_BIT_PROCESS_MANAGE)
#define CAP_RIGHT_RESOURCE_ALLOC       (UINT64_C(1) << CAP_RIGHT_BIT_RESOURCE_ALLOC)
#define CAP_RIGHT_HMEM_CREATE          (UINT64_C(1) << CAP_RIGHT_BIT_HMEM_CREATE)
#define CAP_RIGHT_HMEM_MAP_CPU         (UINT64_C(1) << CAP_RIGHT_BIT_HMEM_MAP_CPU)
#define CAP_RIGHT_HMEM_MAP_DEVICE      (UINT64_C(1) << CAP_RIGHT_BIT_HMEM_MAP_DEVICE)
#define CAP_RIGHT_HMEM_PIN             (UINT64_C(1) << CAP_RIGHT_BIT_HMEM_PIN)
#define CAP_RIGHT_HMEM_SHARE           (UINT64_C(1) << CAP_RIGHT_BIT_HMEM_SHARE)
#define CAP_RIGHT_HMEM_MIGRATE         (UINT64_C(1) << CAP_RIGHT_BIT_HMEM_MIGRATE)
#define CAP_RIGHT_HMEM_QUERY           (UINT64_C(1) << CAP_RIGHT_BIT_HMEM_QUERY)
#define CAP_RIGHT_HMEM_DESTROY         (UINT64_C(1) << CAP_RIGHT_BIT_HMEM_DESTROY)
#define CAP_RIGHT_ACCEL_SUBMIT         (UINT64_C(1) << CAP_RIGHT_BIT_ACCEL_SUBMIT)
#define CAP_RIGHT_DEVICE_DMA           (UINT64_C(1) << CAP_RIGHT_BIT_DEVICE_DMA)
#define CAP_RIGHT_BOOTSTRAP_LAUNCH     (UINT64_C(1) << CAP_RIGHT_BIT_BOOTSTRAP_LAUNCH)
#define CAP_RIGHT_BOOTSTRAP_BIND       (UINT64_C(1) << CAP_RIGHT_BIT_BOOTSTRAP_BIND)
/* Only the first program gets this. Who kicks the watchdog says that the system is well. */
#define CAP_RIGHT_BOOTSTRAP_WATCHDOG   (UINT64_C(1) << CAP_RIGHT_BIT_BOOTSTRAP_WATCHDOG)

#define CAP_RIGHT_ALL                  (~UINT64_C(0))

typedef struct capability_entry {
    uint8_t in_use;
    uint32_t id;
    cap_type_t type;
    cap_rights_mask_t rights;
    uint32_t flags;
    uint64_t object_ref;

} capability_entry_old_t;

/*
 * Stable, pointer-free identity for a capability instance in a CSpace.
 * This structure is copied into cross-core transactions, so its layout is a
 * fixed-width wire contract rather than an in-kernel address.
 */
typedef struct bh_cap_locator {
    uint32_t cspace_id;
    uint16_t owner_core;
    uint16_t slot;
    uint32_t generation;
    uint32_t revocation_epoch;
} bh_cap_locator_t;

_Static_assert(sizeof(bh_cap_locator_t) == 16U, "capability locator wire size");
_Static_assert(offsetof(bh_cap_locator_t, cspace_id) == 0U, "capability locator cspace offset");
_Static_assert(offsetof(bh_cap_locator_t, owner_core) == 4U, "capability locator owner offset");
_Static_assert(offsetof(bh_cap_locator_t, slot) == 6U, "capability locator slot offset");
_Static_assert(offsetof(bh_cap_locator_t, generation) == 8U, "capability locator generation offset");
_Static_assert(offsetof(bh_cap_locator_t, revocation_epoch) == 12U, "capability locator epoch offset");

/* Transitional source compatibility: this handle is now pointer-free. */
typedef bh_cap_locator_t cap_handle_t;

typedef struct cap_instance_id {
    uint32_t origin_core;       // The core that authoritatively owns the object
    uint64_t object_id;         // The unique ID of the underlying kernel object
    uint32_t slot_gen;          // Generation number of the local CNode slot
    uint64_t rights_digest;     // Hash or bitmask of the granted rights
} cap_instance_id_t;

// Redefine capability_entry_t with handles to avoid use-after-free
typedef struct __attribute__((aligned(16))) capability_entry_new {
    uint8_t in_use;
    uint8_t state; // cap_state_t
    uint32_t id;
    cap_type_t type;
    uint32_t flags;
    cap_rights_mask_t rights;
    uint64_t object_ref;

    bh_cap_locator_t parent;       // Who delegated this to me?
    bh_cap_locator_t first_child;  // Who did I delegate this to?
    bh_cap_locator_t next_sibling; // Other capabilities delegated from the same parent

    uint32_t generation;

    // Memory/Frame Ownership
    uint32_t owner_core;

    uint32_t active_pins;
    uint32_t scope_id;

    // Distributed consistency fields
    cap_instance_id_t instance_id;
    uint64_t revocation_epoch;

    uint32_t remote_child_cores; /* CPUs that may hold a direct child */
    uint32_t remote_depth;       /* CPU boundaries between this entry and its root */
    uint32_t install_request;    /* names the request of the parent's CPU that made it, or 0 */
    /* Entry positions + 1, or 0. An entry whose parent is on another CPU is in an arrival
     * list, see cap_arrival_add(). Any other child is in the list of its siblings. */
    uint32_t arrival_next;
    uint32_t list_prev;
} capability_entry_new_t;

typedef enum {
    CAP_STATE_FREE = 0,
    CAP_STATE_LIVE = 1,
    CAP_STATE_REVOKING = 2,
    CAP_STATE_REVOKED = 3,
    CAP_STATE_QUARANTINED = 4,
} cap_state_t;

// Replace old struct with new
#define capability_entry_t capability_entry_new_t

/* A CSpace starts as one page with BH_CAP_FIRST_SLOTS entries. When these are in use it gets
 * more, a page at a time, which it keeps until it is destroyed. Entries never move. */
#define BH_CAP_FIRST_SLOTS 20U
#define BH_CAP_BLOCK_SLOTS ((uint32_t)(4096U / sizeof(capability_entry_t)))
#define BH_CAP_MAX_BLOCKS 40U
#define BH_CAP_MAX_SLOTS (BH_CAP_FIRST_SLOTS + BH_CAP_MAX_BLOCKS * BH_CAP_BLOCK_SLOTS)

typedef struct __attribute__((aligned(64))) capability_table {
    capability_entry_t entries[BH_CAP_FIRST_SLOTS]; /* use cap_table_entry() */
    capability_entry_t *blocks[BH_CAP_MAX_BLOCKS];
    bh_id_allocator_t id_allocator; /* its capacity is the number of slots so far */
    uint8_t id_bitmap[(BH_CAP_MAX_SLOTS + 7U) / 8U];
    spinlock_t lock;
    /* Process-owned CSpace. Mutable entries are changed only by owner_core. */
    uint32_t cspace_id;
    uint16_t owner_core;
    uint16_t registry_slot;
    uint64_t owner_pid;
    struct mem_account *account; /* pays for the table and for what its owner allocates */
    uint32_t numa_node;
} capability_table_t;

_Static_assert(sizeof(capability_entry_t) == 160U, "25 entries fill a page");
_Static_assert(sizeof(capability_table_t) <= 4096U, "a new CSpace needs one page");
_Static_assert(BH_CAP_MAX_SLOTS < UINT16_MAX, "capability ids and locators have 16-bit slots");

/* The slots that exist now, used or not. Hold the lock of the table, or be its owner. */
static inline uint32_t cap_table_slots(const capability_table_t *table) {
    return table->id_allocator.capacity;
}

/* NULL if the table has no such slot. */
static inline capability_entry_t *cap_table_entry(const capability_table_t *table,
                                                  uint32_t slot) {
    if (slot < BH_CAP_FIRST_SLOTS) {
        return (capability_entry_t *)&table->entries[slot];
    }
    slot -= BH_CAP_FIRST_SLOTS;
    if (slot >= BH_CAP_MAX_BLOCKS * BH_CAP_BLOCK_SLOTS) {
        return NULL;
    }
    capability_entry_t *block = table->blocks[slot / BH_CAP_BLOCK_SLOTS];
    return block == NULL ? NULL : &block[slot % BH_CAP_BLOCK_SLOTS];
}

/*@
  ensures \result == \null || \valid(\result);
*/
capability_table_t* cap_table_create(void);

/*@
  requires proc != \null;
  requires \valid(proc);
  assigns proc->security_sandbox_ctx;
  ensures \result == 0 || \result == -1 || \result == -2;
*/
int cap_table_init_for_process(bh_process_t* proc);
/* Any failure leaves the table as it was, or partly emptied, and it may be tried again:
 * another CPU has not confirmed that it stopped using what came from this table. */
kstatus_t cap_table_destroy(capability_table_t* table);

/* Asks again to remove what this CPU may have shared although it was told that it failed.
 * Called by each CPU from time to time. */
void cap_remote_retry(void);

/*@
  requires table != \null;
  requires \valid(table);
  requires out_cap_id == \null || \valid(out_cap_id);
  behavior with_out_cap_id:
    assumes out_cap_id != \null;
    assigns *table, *out_cap_id;
  behavior without_out_cap_id:
    assumes out_cap_id == \null;
    assigns *table;
  complete behaviors;
  disjoint behaviors;
  ensures \result == 0 || \result == -1 || \result == -2 || \result == -3;
*/
int cap_table_grant(capability_table_t* table,
                    cap_type_t type,
                    uint64_t object_ref,
                    cap_rights_mask_t rights,
                    uint32_t* out_cap_id);

/* capability_entry_t.flags of CAP_TYPE_MEMORY with a scope_id. Every copy inherits it. */
#define CAP_MEMORY_FLAG_READ_ONLY 1U
#define CAP_MEMORY_FLAG_UNCACHED 2U /* a device reads it, so no CPU may keep it in a cache */
#define CAP_MEMORY_FLAG_DEVICE 4U /* registers: every access reaches the device, in order */

static inline bool cap_memory_is_read_only(const capability_entry_t *entry) {
    return entry->scope_id != 0U && (entry->flags & CAP_MEMORY_FLAG_READ_ONLY) != 0U;
}

static inline bool cap_memory_is_uncached(const capability_entry_t *entry) {
    return entry->scope_id != 0U && (entry->flags & CAP_MEMORY_FLAG_UNCACHED) != 0U;
}

static inline bool cap_memory_is_device(const capability_entry_t *entry) {
    return entry->scope_id != 0U && (entry->flags & CAP_MEMORY_FLAG_DEVICE) != 0U;
}

/* Adds CAP_MEMORY_FLAG_* bits. Only for a new capability without copies and mappings. */
kstatus_t cap_memory_set_flags(capability_table_t *table, uint32_t cap_id, uint32_t flags);

/* The same with a scope, which for CAP_TYPE_MEMORY is the length in bytes. */
int cap_table_grant_scoped(capability_table_t *table, cap_type_t type, uint64_t object_ref,
                           uint32_t scope_id, cap_rights_mask_t rights,
                           uint32_t *out_cap_id);

/*@
  requires table != \null;
  requires \valid_read(table);
  requires out_entry == \null || \valid(out_entry);
  behavior with_out_entry:
    assumes out_entry != \null;
    assigns *out_entry;
  behavior without_out_entry:
    assumes out_entry == \null;
    assigns \nothing;
  complete behaviors;
  disjoint behaviors;
  ensures \result == 0 || \result == -1 || \result == -2 || \result == -3 || \result == -4;
*/
int cap_table_lookup(const capability_table_t* table,
                     uint32_t cap_id,
                     cap_type_t required_type,
                     cap_rights_mask_t required_rights,
                     capability_entry_t* out_entry);

typedef struct bh_thread_object {
    uint64_t tid;
    struct bh_thread *thread;
} bh_thread_object_t;

typedef struct bh_process_object {
    uint32_t pid;
    struct bh_process *process;
} bh_process_object_t;

typedef struct bh_memory_object {
    phys_addr_t base;
    size_t size;
    uint32_t flags;
} bh_memory_object_t;

kstatus_t cap_lookup_thread(const capability_table_t *table, uint32_t cap_id, cap_rights_mask_t required_rights, bh_thread_object_t *out);
kstatus_t cap_lookup_process(const capability_table_t *table, uint32_t cap_id, cap_rights_mask_t required_rights, bh_process_object_t *out);
kstatus_t cap_lookup_memory(const capability_table_t *table, uint32_t cap_id, cap_rights_mask_t required_rights, bh_memory_object_t *out);

typedef struct bh_endpoint_object {
    uintptr_t endpoint_id;
    void *endpoint_ref;
} bh_endpoint_object_t;

kstatus_t cap_lookup_endpoint(const capability_table_t *table, uint32_t cap_id, cap_rights_mask_t required_rights, bh_endpoint_object_t *out);

typedef struct cap_validation_request {
    uint32_t cap_id;
    cap_type_t expected_object_type;
    cap_rights_mask_t required_rights;
    uint64_t requester_pid;
    uint64_t expected_generation;
} cap_validation_request_t;

/**
 * @brief Canonical fail-closed capability validation.
 *
 * @param table Pointer to the capability table.
 * @param req Validation request parameters.
 * @param out_entry Optional output pointer to receive the validated entry.
 * @return K_OK on success, or an appropriate K_ERR_* on failure.
 */
kstatus_t cap_validate_ex(capability_table_t *table,
                          const cap_validation_request_t *req,
                          capability_entry_t *out_entry);

/**
 * @brief Atomically validates a capability and increments its active_pins counter.
 *
 * Prevents concurrent revocation from freeing the underlying object until
 * cap_unpin() is called.
 */
kstatus_t cap_validate_and_pin(capability_table_t *table,
                               const cap_validation_request_t *req,
                               capability_entry_t *out_entry,
                               uint32_t *out_pinned_slot);

typedef struct cap_same_object_request {
    uint32_t own_cap;       /* what the caller holds: an endpoint or a process */
    uint32_t presented_cap; /* what it was given */
    cap_rights_mask_t required_rights; /* of the presented one */
    uint64_t requester_pid;
} cap_same_object_request_t;

/**
 * @brief Whether two capabilities in one table name the same object (ADR-056).
 *
 * Looks at both in one step, so a revoke comes either before both or after both.
 *
 * @param out_type, out_object What they name. Set only with K_OK.
 * @return K_OK for yes and K_ERR_DENIED for no, whatever the reason is. K_ERR_CAP_INVALID if
 *         the own capability is not valid, K_ERR_UNSUPPORTED if it names another kind of
 *         object, K_ERR_INVALID_ARG if the object type does not have such rights.
 */
kstatus_t cap_same_object(capability_table_t *table, const cap_same_object_request_t *req,
                          cap_type_t *out_type, uint64_t *out_object);

/** @brief BH_CAP_OP_SAME_OBJECT. Call on the home CPU of the table. */
kstatus_t cap_same_object_invoke(capability_table_t *table, uint64_t requester_pid,
                                 uint32_t own_cap, uintptr_t request, uintptr_t reserved);

/**
 * @brief Decrements active_pins for a previously pinned capability slot.
 */
void cap_unpin(capability_table_t *table, uint32_t pinned_slot);

/* Whether table has a live capability with these rights to the object. It searches the whole
 * table: use an id and cap_table_lookup() where there is one. */
bool cap_table_holds(capability_table_t *table, cap_type_t type, uint64_t object_ref,
                     cap_rights_mask_t rights);

/*@
  requires src != \null;
  requires dst != \null;
  requires \valid(src);
  requires \valid(dst);
  requires out_new_cap_id == \null || \valid(out_new_cap_id);
  behavior with_out_new_cap_id:
    assumes out_new_cap_id != \null;
    assigns *dst, *out_new_cap_id;
  behavior without_out_new_cap_id:
    assumes out_new_cap_id == \null;
    assigns *dst;
  complete behaviors;
  disjoint behaviors;
  ensures \result == 0 || \result == -1 || \result == -2 || \result == -3 || \result == -4 || \result == -5;
*/
int cap_table_delegate(capability_table_t* src,
                       capability_table_t* dst,
                       uint32_t cap_id,
                       cap_rights_mask_t delegated_rights,
                       uint32_t* out_new_cap_id);

/* Pending IPC transfers retain only this locator, never CSpace storage.
 * Capture/install are owner-core operations. Foreign-owner installation fails
 * closed until an owner-routed, lifetime-safe transfer protocol is available. */
kstatus_t bh_cap_transfer_capture(capability_table_t *table, uint32_t cap_id,
                                   cap_rights_mask_t rights,
                                   bh_cap_locator_t *out_locator);
kstatus_t bh_cap_transfer_install(const bh_cap_locator_t *locator,
                                   capability_table_t *destination,
                                   cap_rights_mask_t rights,
                                   uint32_t *out_cap_id);

/* Lends to destination what somebody lent to source: a sibling of that entry, not its child, so it
 * outlives source and ends when the lender closes its own. source needs no right to delegate,
 * because the lender decides. Both tables belong to the calling CPU, and this may wait for the
 * CPU of the lender. K_ERR_CAP_STALE if source may not use it any more. */
kstatus_t cap_table_inherit(const capability_table_t *source, uint32_t cap_id,
                            capability_table_t *destination, cap_rights_mask_t rights,
                            uint32_t *out_cap_id);

/* What the CPU that installs a captured capability would otherwise have to ask its owner
 * for. It spares that CPU the question, and authorizes nothing by itself. */
typedef struct {
    uint64_t object_ref;
    uint64_t object_id;
    unsigned long ended_shares; /* of the owner CPU, when it made the offer */
    uint32_t type;
    uint32_t flags;
    uint32_t scope_id;
    uint32_t object_core;
    uint32_t origin_core;
    uint16_t remote_depth;
    uint16_t for_core;
    bool valid;
} bh_cap_offer_t;

/* Offers a captured capability to a CPU that will probably install it. Call on the CPU that
 * captured it. *out is not valid if there is nothing to offer, which is not an error. */
void bh_cap_transfer_offer(const bh_cap_locator_t *locator, cap_rights_mask_t rights,
                           uint32_t for_core, bh_cap_offer_t *out);
/* bh_cap_transfer_install(), without asking the owner CPU if the offer still holds. */
kstatus_t bh_cap_transfer_take(const bh_cap_locator_t *locator, const bh_cap_offer_t *offer,
                               capability_table_t *destination, cap_rights_mask_t rights,
                               uint32_t *out_cap_id);

/* 0, CAP_REVOKE_NO_ENTRY if cap_id names nothing (any more), or why it is still there. */
#define CAP_REVOKE_NO_ENTRY (-2)
int cap_table_revoke(capability_table_t* table, uint32_t cap_id);

/* For a system call that may run away from the home CPU of its program. Takes an entry
 * of the program's CSpace, and names one that this CPU may look up instead: the same one
 * at home, or a copy of an endpoint capability. Without a copy the thread goes home.
 * It says nothing about whether the capability is valid or what it allows.
 * Call it, and look up again, after every wait. This call itself may wait. */
kstatus_t cap_use_here(capability_table_t **table, uint32_t *cap_id);
/* Continues the system call on the CPU that owns the CSpace of its program. */
kstatus_t cap_go_home(const capability_table_t *home);

/* Lets other CPUs share capabilities with the calling CPU. Call once per CPU, after
 * its scheduler tick has started. */
kstatus_t cap_remote_cpu_online(void);

#endif // BHARAT_CAPABILITY_H
