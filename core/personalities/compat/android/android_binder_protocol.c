#include "compat/android/android_binder_protocol.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define PROTO_MAGIC_ACTIVE 0x42494E44U /* "BIND" */
#define PROTO_MAGIC_DEAD   0x4445444EU /* "DEDN" */
#define PROTO_CTX_SLOT_MASK 0xFFU
#define PROTO_OBJECT_SLOT_MASK 0xFFU
#define PROTO_MAX_CTX_GENERATION 0x00FFFFFFU
#define PROTO_MAX_OBJECT_GENERATION 0x00FFFFFFU
#define PROTO_MAX_OBJECT_REFS ANDROID_BINDER_MAX_REFS_PER_NODE

typedef struct {
    uint32_t handle;
    uint64_t cookie;
    uint32_t code;
    uint32_t flags;
    int32_t sender_pid;
    uint32_t sender_euid;
    uint64_t data_size;
    uint64_t offsets_size;
    uint64_t data_buffer;
    uint64_t data_offsets;
} proto_txn_wire_t;

typedef struct {
    uint64_t write_size;
    uint64_t write_consumed;
    uint64_t write_buffer;
    uint64_t read_size;
    uint64_t read_consumed;
    uint64_t read_buffer;
} proto_bwr_wire_t;

typedef struct {
    int in_use;
    uint32_t client_context_id;
    uint32_t token;
    uint32_t service_id;
    uint32_t code;
    uint32_t sender_pid;
    android_sec_sid_t sender_sid;
    uint32_t target_generation;
    uint32_t object_offsets_count;
    uint32_t object_offsets[ANDROID_BINDER_PROTO_MAX_TXN_OBJECTS];
    int delivered;
} proto_pending_call_t;

typedef struct {
    int in_use;
    uint32_t service_id;
    uint32_t domain;
    uint32_t owner_context_id;
} proto_service_domain_t;

typedef struct {
    int in_use;
    android_binder_handle_t handle;
    uint32_t owner_context_id;
} proto_context_manager_t;

typedef struct {
    int in_use;
    uint32_t generation;
    uint32_t context_id;
    android_binder_protocol_t* ctx;
} proto_context_slot_t;

typedef struct {
    int in_use;
    uint32_t generation;
    uint32_t object_id;
    uint32_t owner_context_id;
    uint32_t domain;
    android_binder_handle_t core_handle;
    uint32_t strong_refs;
    uint32_t weak_refs;
} proto_object_slot_t;

typedef struct {
    int in_use;
    uint32_t owner_context_id;
    uint32_t thread_id;
    uint32_t size;
    uint64_t user_addr;
} proto_buffer_slot_t;

typedef struct {
    uint64_t user_addr;
    uint32_t size;
} proto_planned_buffer_t;

typedef struct {
    uint32_t object_offset;
    uint32_t object_id;
    uint32_t receiver_slot;
    uint32_t receiver_wire_handle;
    int weak_only;
} proto_object_plan_entry_t;

typedef struct {
    android_binder_protocol_t* receiver;
    uint32_t count;
    proto_object_plan_entry_t entries[ANDROID_BINDER_PROTO_MAX_TXN_OBJECTS];
} proto_object_plan_t;

static proto_pending_call_t g_pending_calls[ANDROID_BINDER_PROTO_MAX_PENDING_CALLS];
static proto_service_domain_t g_service_domains[ANDROID_BINDER_PROTO_MAX_SERVICE_DOMAINS];
static proto_context_manager_t g_context_managers[ANDROID_BINDER_DOMAIN_MAX];
static proto_context_slot_t g_contexts[ANDROID_BINDER_PROTO_MAX_CONTEXTS];
static proto_object_slot_t g_objects[ANDROID_BINDER_PROTO_MAX_OBJECTS];
static proto_buffer_slot_t g_buffers[ANDROID_BINDER_PROTO_MAX_BUFFERS];
static uint32_t g_next_call_token = 1U;
static volatile uint32_t g_proto_lock = 0U;

/*
 * Bounded non-blocking serialization. It never spins and never waits, so it
 * cannot deadlock with any scheduler or cross-core transport. A collision is
 * reported as ANDROID_BINDER_PROTO_ERR_BUSY. Host concurrency tests retry on
 * BUSY. This is not a production SMP lock claim.
 */
static int proto_trylock(void) {
    return __atomic_exchange_n(&g_proto_lock, 1U, __ATOMIC_ACQUIRE) == 0U;
}

static void proto_unlock(void) {
    __atomic_store_n(&g_proto_lock, 0U, __ATOMIC_RELEASE);
}

static uint32_t proto_rd32(const uint8_t* p) {
    return ((uint32_t)p[0]) | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t proto_rd64(const uint8_t* p) {
    return (uint64_t)proto_rd32(p) | ((uint64_t)proto_rd32(p + 4) << 32);
}

static void proto_wr32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xffU);
    p[1] = (uint8_t)((v >> 8) & 0xffU);
    p[2] = (uint8_t)((v >> 16) & 0xffU);
    p[3] = (uint8_t)((v >> 24) & 0xffU);
}

static void proto_wr64(uint8_t* p, uint64_t v) {
    proto_wr32(p, (uint32_t)v);
    proto_wr32(p + 4, (uint32_t)(v >> 32));
}

static int proto_abi_valid(android_binder_abi_t abi) {
    return (uint32_t)abi < (uint32_t)ANDROID_BINDER_ABI_MAX;
}

static int proto_abi_is64(android_binder_abi_t abi) {
    return abi == ANDROID_BINDER_ABI_X86_64 ||
           abi == ANDROID_BINDER_ABI_ARM64 ||
           abi == ANDROID_BINDER_ABI_RISCV64;
}

static uint32_t proto_ptr_size(android_binder_abi_t abi) {
    return proto_abi_is64(abi) ? 8U : 4U;
}

static uint32_t proto_bwr_size(android_binder_abi_t abi) {
    return proto_abi_is64(abi) ? ANDROID_BINDER_BWR_SIZE_64
                               : ANDROID_BINDER_BWR_SIZE_32;
}

static uint32_t proto_txn_size(android_binder_abi_t abi) {
    return proto_abi_is64(abi) ? ANDROID_BINDER_TXN_SIZE_64
                               : ANDROID_BINDER_TXN_SIZE_32;
}

static uint32_t proto_bc_transaction(android_binder_abi_t abi) {
    return proto_abi_is64(abi) ? ANDROID_BINDER_BC_TRANSACTION_64
                               : ANDROID_BINDER_BC_TRANSACTION_32;
}

static uint32_t proto_bc_reply(android_binder_abi_t abi) {
    return proto_abi_is64(abi) ? ANDROID_BINDER_BC_REPLY_64
                               : ANDROID_BINDER_BC_REPLY_32;
}

static uint32_t proto_br_transaction(android_binder_abi_t abi) {
    return proto_abi_is64(abi) ? ANDROID_BINDER_BR_TRANSACTION_64
                               : ANDROID_BINDER_BR_TRANSACTION_32;
}

static uint32_t proto_br_reply(android_binder_abi_t abi) {
    return proto_abi_is64(abi) ? ANDROID_BINDER_BR_REPLY_64
                               : ANDROID_BINDER_BR_REPLY_32;
}

#define PROTO_IOC(dir, type, nr, size) \
    ((((uint32_t)(dir)) << 30) | (((uint32_t)(size) & 0x3fffU) << 16) | \
     (((uint32_t)(type) & 0xffU) << 8) | ((uint32_t)(nr) & 0xffU))

static void proto_diag_inc(uint32_t* counter) {
    if (*counter < UINT32_MAX) {
        (*counter)++;
    }
}

static void proto_diag_add(uint32_t* counter, uint32_t amount) {
    if (*counter > UINT32_MAX - amount) {
        *counter = UINT32_MAX;
    } else {
        *counter += amount;
    }
}

static uint32_t proto_ctx_id_encode(uint32_t slot, uint32_t generation) {
    return (generation << 8) | (slot + 1U);
}

static int proto_ctx_slot_from_id(uint32_t context_id, uint32_t* out_slot,
                                  uint32_t* out_generation) {
    uint32_t low = context_id & PROTO_CTX_SLOT_MASK;
    if (low == 0U || low > ANDROID_BINDER_PROTO_MAX_CONTEXTS) {
        return 0;
    }
    uint32_t generation = context_id >> 8;
    if (generation == 0U) {
        return 0;
    }
    *out_slot = low - 1U;
    *out_generation = generation;
    return 1;
}

static int proto_ctx_valid_locked(const android_binder_protocol_t* ctx) {
    if (!ctx || ctx->magic != PROTO_MAGIC_ACTIVE || ctx->closed != 0 ||
        !proto_abi_valid(ctx->abi)) {
        return 0;
    }
    uint32_t slot = 0U;
    uint32_t generation = 0U;
    if (!proto_ctx_slot_from_id(ctx->context_id, &slot, &generation)) {
        return 0;
    }
    const proto_context_slot_t* entry = &g_contexts[slot];
    return entry->in_use && entry->ctx == ctx &&
           entry->context_id == ctx->context_id &&
           entry->generation == generation;
}

static android_binder_protocol_t* proto_ctx_lookup_locked(uint32_t context_id) {
    uint32_t slot = 0U;
    uint32_t generation = 0U;
    if (context_id == 0U ||
        !proto_ctx_slot_from_id(context_id, &slot, &generation)) {
        return NULL;
    }
    proto_context_slot_t* entry = &g_contexts[slot];
    if (!entry->in_use || entry->context_id != context_id ||
        entry->generation != generation || !entry->ctx) {
        return NULL;
    }
    android_binder_protocol_t* ctx = entry->ctx;
    if (ctx->magic != PROTO_MAGIC_ACTIVE || ctx->closed != 0 ||
        ctx->context_id != context_id) {
        return NULL;
    }
    return ctx;
}

static uint32_t proto_active_context_count_locked(void) {
    uint32_t count = 0U;
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_CONTEXTS; i++) {
        if (g_contexts[i].in_use) {
            count++;
        }
    }
    return count;
}

static android_binder_protocol_thread_t* proto_thread_find_locked(
    android_binder_protocol_t* ctx, uint32_t thread_id) {
    if (thread_id == 0U) {
        return NULL;
    }
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_THREAD_RECORDS; i++) {
        if (ctx->threads[i].in_use &&
            ctx->threads[i].thread_id == thread_id) {
            return &ctx->threads[i];
        }
    }
    return NULL;
}

static uint32_t proto_active_threads_locked(const android_binder_protocol_t* ctx) {
    uint32_t count = 0U;
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_THREAD_RECORDS; i++) {
        if (ctx->threads[i].in_use && !ctx->threads[i].exited) {
            count++;
        }
    }
    return count;
}

static uint32_t proto_object_id_encode(uint32_t slot, uint32_t generation) {
    return (generation << 8) | (slot + 1U);
}

static int proto_object_slot_from_id(uint32_t object_id, uint32_t* out_slot,
                                     uint32_t* out_generation) {
    uint32_t low = object_id & PROTO_OBJECT_SLOT_MASK;
    if (low == 0U || low > ANDROID_BINDER_PROTO_MAX_OBJECTS) {
        return 0;
    }
    uint32_t generation = object_id >> 8;
    if (generation == 0U) {
        return 0;
    }
    *out_slot = low - 1U;
    *out_generation = generation;
    return 1;
}

static proto_object_slot_t* proto_object_lookup_locked(uint32_t object_id) {
    uint32_t slot = 0U;
    uint32_t generation = 0U;
    if (object_id == 0U ||
        !proto_object_slot_from_id(object_id, &slot, &generation)) {
        return NULL;
    }
    proto_object_slot_t* obj = &g_objects[slot];
    if (!obj->in_use || obj->object_id != object_id ||
        obj->generation != generation) {
        return NULL;
    }
    return obj;
}

static int proto_object_core_match(const android_binder_handle_t* a,
                                   const android_binder_handle_t* b) {
    if (a->service_id != b->service_id ||
        a->home_core != b->home_core) {
        return 0;
    }
    if (a->service_id == 0U && a->home_core == 0U) {
        return 1;
    }
    return a->generation == b->generation;
}

static proto_object_slot_t* proto_object_find_by_core_locked(
    uint32_t domain, const android_binder_handle_t* core) {
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_OBJECTS; i++) {
        proto_object_slot_t* obj = &g_objects[i];
        if (obj->in_use && obj->domain == domain &&
            proto_object_core_match(&obj->core_handle, core)) {
            return obj;
        }
    }
    return NULL;
}

static proto_object_slot_t* proto_object_create_locked(
    android_binder_protocol_t* ctx, const android_binder_handle_t* core,
    uint32_t owner_context_id) {
    uint32_t slot = ANDROID_BINDER_PROTO_MAX_OBJECTS;
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_OBJECTS; i++) {
        if (!g_objects[i].in_use) {
            slot = (uint32_t)i;
            break;
        }
    }
    if (slot >= ANDROID_BINDER_PROTO_MAX_OBJECTS) {
        if (ctx) {
            proto_diag_inc(&ctx->diag.object_limit_rejections);
        }
        return NULL;
    }
    proto_object_slot_t* obj = &g_objects[slot];
    uint32_t generation = obj->generation + 1U;
    if (generation == 0U || generation > PROTO_MAX_OBJECT_GENERATION) {
        generation = 1U;
    }
    memset(obj, 0, sizeof(*obj));
    obj->in_use = 1;
    obj->generation = generation;
    obj->object_id = proto_object_id_encode(slot, generation);
    obj->owner_context_id = owner_context_id;
    obj->domain = ctx ? ctx->domain : 0U;
    obj->core_handle = *core;
    if (ctx) {
        proto_diag_inc(&ctx->diag.objects_registered);
    }
    return obj;
}

static proto_object_slot_t* proto_object_get_or_create_locked(
    android_binder_protocol_t* ctx, const android_binder_handle_t* core,
    uint32_t owner_context_id, int allow_shared_owner, int* out_rc) {
    if (out_rc) {
        *out_rc = ANDROID_BINDER_PROTO_OK;
    }
    proto_object_slot_t* obj =
        proto_object_find_by_core_locked(ctx->domain, core);
    if (obj) {
        if (owner_context_id != 0U) {
            if (obj->owner_context_id == 0U) {
                obj->owner_context_id = owner_context_id;
            } else if (obj->owner_context_id != owner_context_id &&
                       !allow_shared_owner) {
                proto_diag_inc(&ctx->diag.unauthorized_ref_rejections);
                if (out_rc) {
                    *out_rc = ANDROID_BINDER_PROTO_ERR_ACCESS_DENIED;
                }
                return NULL;
            }
        }
        return obj;
    }
    obj = proto_object_create_locked(ctx, core, owner_context_id);
    if (!obj) {
        if (out_rc) {
            *out_rc = ANDROID_BINDER_PROTO_ERR_NO_SPACE;
        }
    }
    return obj;
}

static android_binder_protocol_handle_t* proto_handle_find_locked(
    android_binder_protocol_t* ctx, uint32_t wire_handle) {
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_HANDLES; i++) {
        if (ctx->handles[i].in_use &&
            ctx->handles[i].wire_handle == wire_handle) {
            return &ctx->handles[i];
        }
    }
    return NULL;
}

static uint32_t proto_active_object_count_locked(void) {
    uint32_t count = 0U;
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_OBJECTS; i++) {
        if (g_objects[i].in_use) {
            count++;
        }
    }
    return count;
}

static uint32_t proto_active_buffer_count_locked(void) {
    uint32_t count = 0U;
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_BUFFERS; i++) {
        if (g_buffers[i].in_use) {
            count++;
        }
    }
    return count;
}

static uint32_t proto_free_buffer_slots_locked(void) {
    return ANDROID_BINDER_PROTO_MAX_BUFFERS -
           proto_active_buffer_count_locked();
}

static uint32_t proto_object_ref_total_locked(int strong) {
    uint32_t total = 0U;
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_OBJECTS; i++) {
        if (!g_objects[i].in_use) {
            continue;
        }
        uint32_t add = strong ? g_objects[i].strong_refs
                              : g_objects[i].weak_refs;
        proto_diag_add(&total, add);
    }
    return total;
}

static uint32_t proto_active_loopers_locked(
    const android_binder_protocol_t* ctx) {
    uint32_t count = 0U;
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_THREAD_RECORDS; i++) {
        const android_binder_protocol_thread_t* t = &ctx->threads[i];
        if (t->in_use && !t->exited &&
            (t->looper_state == ANDROID_BINDER_PROTO_LOOPER_REGISTERED ||
             t->looper_state == ANDROID_BINDER_PROTO_LOOPER_ENTERED)) {
            count++;
        }
    }
    return count;
}

static proto_buffer_slot_t* proto_buffer_find_locked(uint32_t owner_context_id,
                                                     uint64_t user_addr) {
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_BUFFERS; i++) {
        proto_buffer_slot_t* b = &g_buffers[i];
        if (b->in_use && b->owner_context_id == owner_context_id &&
            b->user_addr == user_addr) {
            return b;
        }
    }
    return NULL;
}

static int proto_buffer_addr_in_use_locked(uint32_t owner_context_id,
                                           uint64_t user_addr) {
    return proto_buffer_find_locked(owner_context_id, user_addr) != NULL;
}

static void proto_note_fault(android_binder_protocol_t* ctx) {
    proto_diag_inc(&ctx->diag.fault_rejections);
    proto_diag_inc(&ctx->diag.user_copy_failures);
}

static void proto_note_abi_request(android_binder_protocol_t* ctx) {
    if (proto_abi_is64(ctx->abi)) {
        proto_diag_inc(&ctx->diag.abi64_requests);
    } else {
        proto_diag_inc(&ctx->diag.abi32_requests);
    }
}

static uint64_t proto_max_user_addr(const android_binder_protocol_t* ctx) {
    return proto_abi_is64(ctx->abi) ? UINT64_MAX : (uint64_t)UINT32_MAX;
}

static int proto_ptr_ok(const android_binder_protocol_t* ctx, uint64_t addr) {
    return addr != 0U && addr <= proto_max_user_addr(ctx);
}

static int proto_range_ok(const android_binder_protocol_t* ctx,
                          uint64_t addr, uint64_t size) {
    if (size == 0U) {
        return 1;
    }
    uint64_t max_addr = proto_max_user_addr(ctx);
    if (addr == 0U || addr > max_addr) {
        return 0;
    }
    if (size > max_addr - addr) {
        return 0;
    }
    return 1;
}

static uint32_t proto_align4(uint32_t value) {
    return (value + 3U) & ~3U;
}

static int proto_copy_from(android_binder_protocol_t* ctx, void* dst,
                           uint64_t addr, size_t size) {
    if (!ctx->copy.from_user || size == 0U) {
        return size == 0U ? 0 : -1;
    }
    return ctx->copy.from_user(ctx->copy.user, dst, addr, size) == 0 ? 0 : -1;
}

static int proto_copy_to(android_binder_protocol_t* ctx, uint64_t addr,
                         const void* src, size_t size) {
    if (!ctx->copy.to_user || size == 0U) {
        return size == 0U ? 0 : -1;
    }
    return ctx->copy.to_user(ctx->copy.user, addr, src, size) == 0 ? 0 : -1;
}

static void proto_encode_bwr(android_binder_abi_t abi, uint8_t* out,
                             const proto_bwr_wire_t* bwr) {
    if (proto_abi_is64(abi)) {
        proto_wr64(out + 0, bwr->write_size);
        proto_wr64(out + 8, bwr->write_consumed);
        proto_wr64(out + 16, bwr->write_buffer);
        proto_wr64(out + 24, bwr->read_size);
        proto_wr64(out + 32, bwr->read_consumed);
        proto_wr64(out + 40, bwr->read_buffer);
    } else {
        proto_wr32(out + 0, (uint32_t)bwr->write_size);
        proto_wr32(out + 4, (uint32_t)bwr->write_consumed);
        proto_wr32(out + 8, (uint32_t)bwr->write_buffer);
        proto_wr32(out + 12, (uint32_t)bwr->read_size);
        proto_wr32(out + 16, (uint32_t)bwr->read_consumed);
        proto_wr32(out + 20, (uint32_t)bwr->read_buffer);
    }
}

static void proto_decode_bwr(android_binder_abi_t abi, const uint8_t* in,
                             proto_bwr_wire_t* bwr) {
    if (proto_abi_is64(abi)) {
        bwr->write_size = proto_rd64(in + 0);
        bwr->write_consumed = proto_rd64(in + 8);
        bwr->write_buffer = proto_rd64(in + 16);
        bwr->read_size = proto_rd64(in + 24);
        bwr->read_consumed = proto_rd64(in + 32);
        bwr->read_buffer = proto_rd64(in + 40);
    } else {
        bwr->write_size = proto_rd32(in + 0);
        bwr->write_consumed = proto_rd32(in + 4);
        bwr->write_buffer = proto_rd32(in + 8);
        bwr->read_size = proto_rd32(in + 12);
        bwr->read_consumed = proto_rd32(in + 16);
        bwr->read_buffer = proto_rd32(in + 20);
    }
}

static void proto_decode_txn(android_binder_abi_t abi, const uint8_t* p,
                             proto_txn_wire_t* w) {
    if (proto_abi_is64(abi)) {
        w->handle = proto_rd32(p + 0);
        w->cookie = proto_rd64(p + 8);
        w->code = proto_rd32(p + 16);
        w->flags = proto_rd32(p + 20);
        w->sender_pid = (int32_t)proto_rd32(p + 24);
        w->sender_euid = proto_rd32(p + 28);
        w->data_size = proto_rd64(p + 32);
        w->offsets_size = proto_rd64(p + 40);
        w->data_buffer = proto_rd64(p + 48);
        w->data_offsets = proto_rd64(p + 56);
    } else {
        w->handle = proto_rd32(p + 0);
        w->cookie = proto_rd32(p + 4);
        w->code = proto_rd32(p + 8);
        w->flags = proto_rd32(p + 12);
        w->sender_pid = (int32_t)proto_rd32(p + 16);
        w->sender_euid = proto_rd32(p + 20);
        w->data_size = proto_rd32(p + 24);
        w->offsets_size = proto_rd32(p + 28);
        w->data_buffer = proto_rd32(p + 32);
        w->data_offsets = proto_rd32(p + 36);
    }
}

static void proto_encode_txn(android_binder_abi_t abi, uint8_t* p,
                             uint32_t handle, uint32_t code, uint32_t flags,
                             uint32_t sender_pid, uint32_t sender_euid,
                             uint64_t data_size, uint64_t data_buffer,
                             uint64_t offsets_size, uint64_t offsets_buffer) {
    uint32_t txn_size = proto_txn_size(abi);
    for (uint32_t i = 0; i < txn_size; i++) {
        p[i] = 0U;
    }
    if (proto_abi_is64(abi)) {
        proto_wr32(p + 0, handle);
        proto_wr32(p + 16, code);
        proto_wr32(p + 20, flags);
        proto_wr32(p + 24, sender_pid);
        proto_wr32(p + 28, sender_euid);
        proto_wr64(p + 32, data_size);
        proto_wr64(p + 40, offsets_size);
        proto_wr64(p + 48, data_buffer);
        proto_wr64(p + 56, offsets_buffer);
    } else {
        proto_wr32(p + 0, handle);
        proto_wr32(p + 8, code);
        proto_wr32(p + 12, flags);
        proto_wr32(p + 16, sender_pid);
        proto_wr32(p + 20, sender_euid);
        proto_wr32(p + 24, (uint32_t)data_size);
        proto_wr32(p + 28, (uint32_t)offsets_size);
        proto_wr32(p + 32, (uint32_t)data_buffer);
        proto_wr32(p + 36, (uint32_t)offsets_buffer);
    }
}

static int proto_bc_known_exact(android_binder_abi_t abi, uint32_t cmd) {
    uint32_t ptr = proto_ptr_size(abi);
    uint32_t txn = proto_txn_size(abi);
    uint32_t dir = 1U; /* _IOW */
    uint32_t size = 0U;

    switch (cmd & 0xffU) {
        case 0U:
        case 1U: size = txn; break;
        case 2U: size = 4U; break;
        case 3U: size = ptr; break;
        case 4U:
        case 5U:
        case 6U:
        case 7U: size = 4U; break;
        case 8U:
        case 9U: size = ptr * 2U; break;
        case 10U: size = 8U; break;
        case 11U:
        case 12U:
        case 13U: dir = 0U; size = 0U; break;
        case 14U:
        case 15U: size = 4U + ptr; break;
        case 16U: size = ptr; break;
        case 17U:
        case 18U: size = txn + ptr; break;
        case 19U:
        case 20U: size = 4U + ptr; break;
        case 21U: size = ptr; break;
        default: return 0;
    }
    return cmd == PROTO_IOC(dir, 'c', cmd & 0xffU, size);
}

static int proto_ioctl_known_unsupported(android_binder_abi_t abi, uint32_t cmd) {
    uint32_t ptr = proto_ptr_size(abi);
    uint32_t expected = 0U;

    switch (cmd & 0xffU) {
        case 3U: expected = PROTO_IOC(1U, 'b', 3U, 8U); break; /* idle timeout */
        case 6U: expected = PROTO_IOC(1U, 'b', 6U, 4U); break; /* idle priority */
        case 11U: expected = PROTO_IOC(3U, 'b', 11U, ptr * 3U); break;
        case 12U: expected = PROTO_IOC(3U, 'b', 12U, 24U); break;
        case 13U: expected = PROTO_IOC(1U, 'b', 13U, ptr * 3U); break;
        case 14U: expected = PROTO_IOC(1U, 'b', 14U, 12U); break;
        case 15U: expected = PROTO_IOC(3U, 'b', 15U, 12U); break;
        case 16U: expected = PROTO_IOC(1U, 'b', 16U, 4U); break;
        case 17U: expected = PROTO_IOC(3U, 'b', 17U, 12U); break;
        default: return 0;
    }
    return cmd == expected;
}

/* ---- Global table helpers (protocol lock held) ---- */

static void proto_service_domains_remove_service_locked(uint32_t service_id) {
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_SERVICE_DOMAINS; i++) {
        if (g_service_domains[i].in_use &&
            g_service_domains[i].service_id == service_id) {
            g_service_domains[i].in_use = 0;
            g_service_domains[i].owner_context_id = 0U;
        }
    }
}

static void proto_service_domains_remove_owner_locked(uint32_t context_id) {
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_SERVICE_DOMAINS; i++) {
        if (g_service_domains[i].in_use &&
            g_service_domains[i].owner_context_id == context_id) {
            g_service_domains[i].in_use = 0;
            g_service_domains[i].owner_context_id = 0U;
        }
    }
}

static int proto_service_domain_check_locked(const android_binder_protocol_t* ctx,
                                             uint32_t service_id) {
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_SERVICE_DOMAINS; i++) {
        if (g_service_domains[i].in_use &&
            g_service_domains[i].service_id == service_id) {
            if (g_service_domains[i].domain != ctx->domain) {
                return ANDROID_BINDER_PROTO_ERR_DOMAIN;
            }
            return 0;
        }
    }
    /* A missing record means the service was destroyed; let the hardened
     * core return BAD_HANDLE or STALE_HANDLE for the old handle. */
    return 0;
}

static int proto_service_domain_register_locked(android_binder_protocol_t* ctx,
                                                uint32_t service_id,
                                                int as_service) {
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_SERVICE_DOMAINS; i++) {
        if (g_service_domains[i].in_use &&
            g_service_domains[i].service_id == service_id) {
            if (g_service_domains[i].domain != ctx->domain) {
                proto_diag_inc(&ctx->diag.domain_rejections);
                return ANDROID_BINDER_PROTO_ERR_DOMAIN;
            }
            if (as_service && g_service_domains[i].owner_context_id == 0U) {
                g_service_domains[i].owner_context_id = ctx->context_id;
            }
            return 0;
        }
    }
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_SERVICE_DOMAINS; i++) {
        if (!g_service_domains[i].in_use) {
            g_service_domains[i].in_use = 1;
            g_service_domains[i].service_id = service_id;
            g_service_domains[i].domain = ctx->domain;
            g_service_domains[i].owner_context_id =
                as_service ? ctx->context_id : 0U;
            return 0;
        }
    }
    return ANDROID_BINDER_PROTO_ERR_NO_SPACE;
}

static int proto_resolve_wire_locked(android_binder_protocol_t* ctx,
                                     uint32_t wire_handle,
                                     android_binder_handle_t* out_handle) {
    if (wire_handle == 0U) {
        if (!g_context_managers[ctx->domain].in_use) {
            proto_diag_inc(&ctx->diag.bad_handle_rejections);
            return ANDROID_BINDER_PROTO_ERR_BAD_HANDLE;
        }
        *out_handle = g_context_managers[ctx->domain].handle;
    } else {
        android_binder_protocol_handle_t* found = NULL;
        for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_HANDLES; i++) {
            if (ctx->handles[i].in_use &&
                ctx->handles[i].wire_handle == wire_handle) {
                found = &ctx->handles[i];
                break;
            }
        }
        if (!found) {
            proto_diag_inc(&ctx->diag.bad_handle_rejections);
            return ANDROID_BINDER_PROTO_ERR_BAD_HANDLE;
        }
        if (found->domain != ctx->domain) {
            proto_diag_inc(&ctx->diag.domain_rejections);
            return ANDROID_BINDER_PROTO_ERR_DOMAIN;
        }
        *out_handle = found->core_handle;
    }

    int domain_rc = proto_service_domain_check_locked(ctx, out_handle->service_id);
    if (domain_rc < 0) {
        return domain_rc;
    }
    if (out_handle->home_core >= ANDROID_BINDER_MAX_CORES) {
        return ANDROID_BINDER_PROTO_ERR_MALFORMED;
    }
    return 0;
}

static int proto_map_core_error(int core_rc) {
    switch (core_rc) {
        case ANDROID_BINDER_ERR_STALE_HANDLE:
            return ANDROID_BINDER_PROTO_ERR_STALE_HANDLE;
        case ANDROID_BINDER_ERR_NOT_FOUND:
            return ANDROID_BINDER_PROTO_ERR_BAD_HANDLE;
        case ANDROID_BINDER_ERR_ACCESS_DENIED:
            return ANDROID_BINDER_PROTO_ERR_ACCESS_DENIED;
        case ANDROID_BINDER_ERR_QUEUE_FULL:
            return ANDROID_BINDER_PROTO_ERR_QUEUE_FULL;
        case ANDROID_BINDER_ERR_INVALID_PAYLOAD:
            return ANDROID_BINDER_PROTO_ERR_INVALID_PAYLOAD;
        case ANDROID_BINDER_ERR_MALFORMED:
        case ANDROID_BINDER_ERR_INVALID_CORE:
        case ANDROID_BINDER_ERR_INVALID_PARAM:
            return ANDROID_BINDER_PROTO_ERR_MALFORMED;
        default:
            return ANDROID_BINDER_PROTO_ERR_CORE;
    }
}

static int proto_find_free_pending_call_locked(void) {
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_PENDING_CALLS; i++) {
        if (!g_pending_calls[i].in_use) {
            return (int)i;
        }
    }
    return -1;
}

static proto_pending_call_t* proto_find_pending_token_locked(uint32_t token) {
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_PENDING_CALLS; i++) {
        if (g_pending_calls[i].in_use && g_pending_calls[i].token == token) {
            return &g_pending_calls[i];
        }
    }
    return NULL;
}

static int proto_find_deliverable_pending_call_locked(
    const android_binder_transaction_t* txn) {
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_PENDING_CALLS; i++) {
        proto_pending_call_t* p = &g_pending_calls[i];
        if (!p->in_use || p->delivered) {
            continue;
        }
        if (p->service_id != txn->target.service_id ||
            p->code != txn->code ||
            p->sender_pid != txn->sender_pid ||
            p->sender_sid != txn->sender_sid ||
            p->target_generation != txn->target.generation) {
            continue;
        }
        if (txn->type != BINDER_TRANS_SYNC) {
            continue;
        }
        if (!proto_ctx_lookup_locked(p->client_context_id)) {
            continue;
        }
        return (int)i;
    }
    return -1;
}

static void proto_queue_failure_locked(android_binder_protocol_t* client,
                                       int is_dead) {
    if (!client || !proto_ctx_valid_locked(client)) {
        return;
    }
    uint32_t total = client->pending_dead_replies +
                     client->pending_failed_replies;
    if (total >= ANDROID_BINDER_PROTO_MAX_PENDING_FAILURES) {
        proto_diag_inc(&client->diag.failure_delivery_dropped);
        return;
    }
    if (is_dead) {
        client->pending_dead_replies++;
    } else {
        client->pending_failed_replies++;
    }
}

static void proto_remove_frame_by_token_locked(android_binder_protocol_t* ctx,
                                               uint32_t token) {
    uint32_t kept = 0U;
    for (uint32_t i = 0; i < ctx->reply_stack_count; i++) {
        android_binder_protocol_reply_frame_t* frame = &ctx->reply_stack[i];
        if (frame->call_token == token) {
            frame->active = 0;
            continue;
        }
        if (kept != i) {
            ctx->reply_stack[kept] = *frame;
        }
        kept++;
    }
    ctx->reply_stack_count = kept;
}

static void proto_remove_frame_by_token_everywhere_locked(uint32_t token) {
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_CONTEXTS; i++) {
        if (!g_contexts[i].in_use || !g_contexts[i].ctx) {
            continue;
        }
        android_binder_protocol_t* c = g_contexts[i].ctx;
        if (c->magic == PROTO_MAGIC_ACTIVE && !c->closed) {
            proto_remove_frame_by_token_locked(c, token);
        }
    }
}

static void proto_remove_frame_at_locked(android_binder_protocol_t* ctx,
                                         uint32_t index) {
    if (index >= ctx->reply_stack_count) {
        return;
    }
    for (uint32_t i = index; i + 1U < ctx->reply_stack_count; i++) {
        ctx->reply_stack[i] = ctx->reply_stack[i + 1U];
    }
    ctx->reply_stack_count--;
    ctx->reply_stack[ctx->reply_stack_count].active = 0;
}

static void proto_fail_pending_token_locked(uint32_t token, int is_dead,
                                            uint32_t exclude_client_id,
                                            android_binder_protocol_t* actor) {
    proto_pending_call_t* p = proto_find_pending_token_locked(token);
    if (!p || !p->in_use) {
        return;
    }
    if (p->client_context_id != exclude_client_id && p->client_context_id != 0U) {
        android_binder_protocol_t* client =
            proto_ctx_lookup_locked(p->client_context_id);
        if (client && client != actor) {
            proto_queue_failure_locked(client, is_dead);
        }
    }
    proto_remove_frame_by_token_everywhere_locked(token);
    p->in_use = 0;
    p->delivered = 0;
    p->object_offsets_count = 0U;
    if (actor) {
        proto_diag_inc(&actor->diag.pending_calls_cancelled);
    }
}

static void proto_invalidate_handles_for_object_locked(uint32_t object_id) {
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_CONTEXTS; i++) {
        if (!g_contexts[i].in_use || !g_contexts[i].ctx) {
            continue;
        }
        android_binder_protocol_t* c = g_contexts[i].ctx;
        if (c->magic != PROTO_MAGIC_ACTIVE || c->closed) {
            continue;
        }
        for (size_t h = 0; h < ANDROID_BINDER_PROTO_MAX_HANDLES; h++) {
            android_binder_protocol_handle_t* handle = &c->handles[h];
            if (handle->in_use && !handle->dead &&
                handle->object_id == object_id) {
                handle->dead = 1;
                handle->strong_refs = 0U;
                handle->weak_refs = 0U;
                proto_diag_inc(&c->diag.stale_object_rejections);
            }
        }
    }
}

static void proto_object_destroy_locked(proto_object_slot_t* obj,
                                        int destroy_node) {
    if (!obj || !obj->in_use) {
        return;
    }
    uint32_t object_id = obj->object_id;
    uint32_t owner_id = obj->owner_context_id;
    uint32_t service_id = obj->core_handle.service_id;
    uint32_t home_core = obj->core_handle.home_core;
    uint32_t domain = obj->domain;
    android_binder_protocol_t* actor = proto_ctx_lookup_locked(owner_id);

    proto_invalidate_handles_for_object_locked(object_id);

    obj->in_use = 0;
    obj->object_id = 0U;
    obj->owner_context_id = 0U;
    obj->strong_refs = 0U;
    obj->weak_refs = 0U;
    if (actor) {
        proto_diag_inc(&actor->diag.objects_destroyed);
    }

    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_PENDING_CALLS; i++) {
        proto_pending_call_t* p = &g_pending_calls[i];
        if (p->in_use && p->service_id == service_id) {
            proto_fail_pending_token_locked(p->token, 1, 0U, actor);
        }
    }
    if (destroy_node && service_id != 0U) {
        (void)android_binder_node_destroy(service_id);
    }
    if (service_id != 0U) {
        proto_service_domains_remove_service_locked(service_id);
    }

    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_CONTEXTS; i++) {
        if (!g_contexts[i].in_use || !g_contexts[i].ctx) {
            continue;
        }
        android_binder_protocol_t* c = g_contexts[i].ctx;
        if (c->magic != PROTO_MAGIC_ACTIVE || c->closed) {
            continue;
        }
        if (c->has_service && c->domain == domain &&
            c->self_handle.service_id == service_id &&
            c->self_handle.home_core == home_core) {
            c->has_service = 0;
            c->self_object_id = 0U;
            c->is_context_manager = 0;
            c->reply_stack_count = 0U;
        }
    }
    for (size_t d = 0; d < ANDROID_BINDER_DOMAIN_MAX; d++) {
        if (g_context_managers[d].in_use &&
            g_context_managers[d].handle.service_id == service_id &&
            g_context_managers[d].handle.home_core == home_core) {
            android_binder_protocol_t* mgr =
                proto_ctx_lookup_locked(g_context_managers[d].owner_context_id);
            if (mgr) {
                mgr->is_context_manager = 0;
            }
            g_context_managers[d].in_use = 0;
            g_context_managers[d].owner_context_id = 0U;
        }
    }
}

static void proto_thread_exit_locked(android_binder_protocol_t* ctx,
                                     android_binder_protocol_thread_t* thread) {
    thread->exited = 1;
    thread->looper_state = ANDROID_BINDER_PROTO_LOOPER_EXITED;
    proto_diag_inc(&ctx->diag.thread_exits);

    uint32_t kept = 0U;
    for (uint32_t i = 0; i < ctx->reply_stack_count; i++) {
        android_binder_protocol_reply_frame_t* frame = &ctx->reply_stack[i];
        if (frame->active && frame->thread_id == thread->thread_id) {
            proto_fail_pending_token_locked(frame->call_token, 0,
                                            ctx->context_id, ctx);
            continue;
        }
        if (kept != i) {
            ctx->reply_stack[kept] = *frame;
        }
        kept++;
    }
    ctx->reply_stack_count = kept;
}

static void proto_clear_context_manager_for_owner_locked(uint32_t context_id) {
    for (size_t d = 0; d < ANDROID_BINDER_DOMAIN_MAX; d++) {
        if (!g_context_managers[d].in_use ||
            g_context_managers[d].owner_context_id != context_id) {
            continue;
        }
        g_context_managers[d].in_use = 0;
        g_context_managers[d].owner_context_id = 0U;
        android_binder_protocol_t* owner = proto_ctx_lookup_locked(context_id);
        if (owner) {
            owner->is_context_manager = 0;
        }
    }
}

static uint32_t proto_flat_object_size(android_binder_abi_t abi) {
    return proto_abi_is64(abi) ? ANDROID_BINDER_FLAT_OBJECT_SIZE_64
                               : ANDROID_BINDER_FLAT_OBJECT_SIZE_32;
}

static int proto_read_offset_table_locked(android_binder_protocol_t* ctx,
                                          const proto_txn_wire_t* w,
                                          uint32_t* out_offsets,
                                          uint32_t* out_count) {
    *out_count = 0U;
    if (w->offsets_size == 0U) {
        return 0;
    }
    if (w->data_size == 0U) {
        return ANDROID_BINDER_PROTO_ERR_MALFORMED;
    }
    uint32_t ptr = proto_ptr_size(ctx->abi);
    if ((w->offsets_size % ptr) != 0U) {
        return ANDROID_BINDER_PROTO_ERR_MALFORMED;
    }
    uint64_t count64 = w->offsets_size / ptr;
    if (count64 == 0U || count64 > ANDROID_BINDER_PROTO_MAX_TXN_OBJECTS) {
        proto_diag_inc(&ctx->diag.footprint_limit_rejections);
        return ANDROID_BINDER_PROTO_ERR_LIMIT;
    }
    if (w->data_offsets == 0U) {
        return ANDROID_BINDER_PROTO_ERR_MALFORMED;
    }
    if (!proto_range_ok(ctx, w->data_offsets, w->offsets_size)) {
        return ANDROID_BINDER_PROTO_ERR_OVERFLOW;
    }
    uint8_t raw[ANDROID_BINDER_PROTO_MAX_TXN_OBJECTS * 8U];
    if (proto_copy_from(ctx, raw, w->data_offsets,
                        (size_t)w->offsets_size) != 0) {
        proto_note_fault(ctx);
        return ANDROID_BINDER_PROTO_ERR_FAULT;
    }
    uint32_t flat = proto_flat_object_size(ctx->abi);
    uint32_t prev_end = 0U;
    for (uint32_t i = 0; i < (uint32_t)count64; i++) {
        uint64_t off = ptr == 8U ? proto_rd64(raw + i * 8U)
                                 : proto_rd32(raw + i * 4U);
        if (off > w->data_size || w->data_size - off < flat) {
            return ANDROID_BINDER_PROTO_ERR_MALFORMED;
        }
        if ((off % ptr) != 0U) {
            return ANDROID_BINDER_PROTO_ERR_MALFORMED;
        }
        if (i > 0U && off < prev_end) {
            return ANDROID_BINDER_PROTO_ERR_MALFORMED;
        }
        out_offsets[i] = (uint32_t)off;
        prev_end = (uint32_t)off + flat;
    }
    *out_count = (uint32_t)count64;
    return 0;
}

static int proto_validate_objects_locked(android_binder_protocol_t* ctx,
                                         const proto_txn_wire_t* w,
                                         const uint32_t* offsets,
                                         uint32_t count) {
    uint8_t payload[ANDROID_BINDER_INLINE_PAYLOAD_MAX];
    uint32_t payload_size = (uint32_t)w->data_size;
    if (payload_size > 0U &&
        proto_copy_from(ctx, payload, w->data_buffer, payload_size) != 0) {
        proto_note_fault(ctx);
        return ANDROID_BINDER_PROTO_ERR_FAULT;
    }
    uint32_t ptr = proto_ptr_size(ctx->abi);
    for (uint32_t i = 0; i < count; i++) {
        uint32_t off = offsets[i];
        uint32_t type = proto_rd32(payload + off);
        uint32_t flags = proto_rd32(payload + off + 4U);
        if (flags != 0U) {
            proto_diag_inc(&ctx->diag.object_translation_rejections);
            return ANDROID_BINDER_PROTO_ERR_UNSUPPORTED;
        }
        if (type == ANDROID_BINDER_TYPE_BINDER ||
            type == ANDROID_BINDER_TYPE_WEAK_BINDER) {
            uint64_t token = ptr == 8U ? proto_rd64(payload + off + 8U)
                                       : proto_rd32(payload + off + 8U);
            if (token > UINT32_MAX) {
                proto_diag_inc(&ctx->diag.object_translation_rejections);
                return ANDROID_BINDER_PROTO_ERR_MALFORMED;
            }
            proto_object_slot_t* obj =
                proto_object_lookup_locked((uint32_t)token);
            if (!obj) {
                proto_diag_inc(&ctx->diag.stale_object_rejections);
                proto_diag_inc(&ctx->diag.object_translation_rejections);
                return ANDROID_BINDER_PROTO_ERR_STALE_OBJECT;
            }
            if (obj->owner_context_id != ctx->context_id) {
                proto_diag_inc(&ctx->diag.unauthorized_ref_rejections);
                proto_diag_inc(&ctx->diag.object_translation_rejections);
                return ANDROID_BINDER_PROTO_ERR_ACCESS_DENIED;
            }
            if (obj->domain != ctx->domain) {
                proto_diag_inc(&ctx->diag.domain_rejections);
                proto_diag_inc(&ctx->diag.object_translation_rejections);
                return ANDROID_BINDER_PROTO_ERR_DOMAIN;
            }
        } else if (type == ANDROID_BINDER_TYPE_HANDLE ||
                   type == ANDROID_BINDER_TYPE_WEAK_HANDLE) {
            uint32_t wire = proto_rd32(payload + off + 8U);
            android_binder_protocol_handle_t* h =
                proto_handle_find_locked(ctx, wire);
            if (!h) {
                proto_diag_inc(&ctx->diag.bad_handle_rejections);
                proto_diag_inc(&ctx->diag.object_translation_rejections);
                return ANDROID_BINDER_PROTO_ERR_BAD_HANDLE;
            }
            if (h->dead) {
                proto_diag_inc(&ctx->diag.stale_handle_rejections);
                proto_diag_inc(&ctx->diag.object_translation_rejections);
                return ANDROID_BINDER_PROTO_ERR_STALE_HANDLE;
            }
            if (h->domain != ctx->domain) {
                proto_diag_inc(&ctx->diag.domain_rejections);
                return ANDROID_BINDER_PROTO_ERR_DOMAIN;
            }
            int weak = type == ANDROID_BINDER_TYPE_WEAK_HANDLE;
            if ((!weak && h->strong_refs == 0U) ||
                (weak && h->weak_refs == 0U)) {
                proto_diag_inc(&ctx->diag.stale_handle_rejections);
                proto_diag_inc(&ctx->diag.object_translation_rejections);
                return ANDROID_BINDER_PROTO_ERR_STALE_HANDLE;
            }
            if (!proto_object_lookup_locked(h->object_id)) {
                proto_diag_inc(&ctx->diag.stale_object_rejections);
                proto_diag_inc(&ctx->diag.object_translation_rejections);
                return ANDROID_BINDER_PROTO_ERR_STALE_OBJECT;
            }
        } else if (type == ANDROID_BINDER_TYPE_FD ||
                   type == ANDROID_BINDER_TYPE_FDA ||
                   type == ANDROID_BINDER_TYPE_PTR) {
            proto_diag_inc(&ctx->diag.object_translation_rejections);
            return ANDROID_BINDER_PROTO_ERR_UNSUPPORTED;
        } else {
            proto_diag_inc(&ctx->diag.object_translation_rejections);
            return ANDROID_BINDER_PROTO_ERR_MALFORMED;
        }
    }
    return 0;
}

static int proto_validate_txn_fields_locked(android_binder_protocol_t* ctx,
                                            const proto_txn_wire_t* w,
                                            int is_reply) {
    uint32_t ptr = proto_ptr_size(ctx->abi);

    if (!is_reply) {
        if ((w->flags & ~ANDROID_BINDER_TRANSACTION_TF_ONE_WAY) != 0U) {
            return ANDROID_BINDER_PROTO_ERR_UNSUPPORTED;
        }
    } else if (w->flags != 0U) {
        return ANDROID_BINDER_PROTO_ERR_UNSUPPORTED;
    }

    uint32_t offsets[ANDROID_BINDER_PROTO_MAX_TXN_OBJECTS];
    uint32_t offset_count = 0U;
    int orc = proto_read_offset_table_locked(ctx, w, offsets, &offset_count);
    if (orc < 0) {
        return orc;
    }
    if (offset_count > 0U && !is_reply &&
        (w->flags & ANDROID_BINDER_TRANSACTION_TF_ONE_WAY) != 0U) {
        proto_diag_inc(&ctx->diag.object_translation_rejections);
        return ANDROID_BINDER_PROTO_ERR_UNSUPPORTED;
    }

    if (w->data_size > ANDROID_BINDER_INLINE_PAYLOAD_MAX) {
        proto_diag_inc(&ctx->diag.payload_limit_rejections);
        return ANDROID_BINDER_PROTO_ERR_PAYLOAD_LIMIT;
    }

    if (w->data_size > 0U) {
        if (w->data_buffer == 0U) {
            return ANDROID_BINDER_PROTO_ERR_MALFORMED;
        }
        if (!proto_range_ok(ctx, w->data_buffer, w->data_size)) {
            return ANDROID_BINDER_PROTO_ERR_OVERFLOW;
        }
    }

    if (!is_reply) {
        android_binder_handle_t core;
        int rc = proto_resolve_wire_locked(ctx, w->handle, &core);
        if (rc < 0) {
            return rc;
        }
    } else {
        if (!ctx->has_service) {
            return ANDROID_BINDER_PROTO_ERR_NOT_CONFIGURED;
        }
        if (ctx->reply_stack_count == 0U) {
            proto_diag_inc(&ctx->diag.duplicate_replies_rejected);
            return ANDROID_BINDER_PROTO_ERR_NO_PENDING_CALL;
        }
    }

    if (offset_count > 0U) {
        int vrc = proto_validate_objects_locked(ctx, w, offsets, offset_count);
        if (vrc < 0) {
            return vrc;
        }
    }
    return 0;
}

static int proto_validate_write_stream_locked(android_binder_protocol_t* ctx,
                                              const uint8_t* buf, uint32_t len) {
    uint32_t off = 0U;
    uint32_t count = 0U;
    uint32_t txn_size = proto_txn_size(ctx->abi);
    uint32_t ptr = proto_ptr_size(ctx->abi);
    uint32_t free_buffer_cmd = proto_abi_is64(ctx->abi)
                                   ? ANDROID_BINDER_BC_FREE_BUFFER_64
                                   : ANDROID_BINDER_BC_FREE_BUFFER_32;

    while (off < len) {
        if (len - off < 4U) {
            return ANDROID_BINDER_PROTO_ERR_TRUNCATED;
        }
        if (count >= ANDROID_BINDER_PROTO_MAX_WRITE_COMMANDS) {
            return ANDROID_BINDER_PROTO_ERR_NO_SPACE;
        }
        uint32_t cmd = proto_rd32(buf + off);
        uint32_t payload_off = off + 4U;

        if (cmd == proto_bc_transaction(ctx->abi) ||
            cmd == proto_bc_reply(ctx->abi)) {
            if (len - payload_off < txn_size) {
                return ANDROID_BINDER_PROTO_ERR_TRUNCATED;
            }
            proto_txn_wire_t w;
            proto_decode_txn(ctx->abi, buf + payload_off, &w);
            int rc = proto_validate_txn_fields_locked(
                ctx, &w, cmd == proto_bc_reply(ctx->abi));
            if (rc < 0) {
                return rc;
            }
            off = payload_off + txn_size;
        } else if (cmd == free_buffer_cmd) {
            if (len - payload_off < ptr) {
                return ANDROID_BINDER_PROTO_ERR_TRUNCATED;
            }
            uint64_t addr = ptr == 8U ? proto_rd64(buf + payload_off)
                                      : proto_rd32(buf + payload_off);
            if (addr == 0U) {
                return ANDROID_BINDER_PROTO_ERR_MALFORMED;
            }
            if (addr > proto_max_user_addr(ctx)) {
                return ANDROID_BINDER_PROTO_ERR_OVERFLOW;
            }
            off = payload_off + ptr;
        } else if (cmd == ANDROID_BINDER_BC_ACQUIRE ||
                   cmd == ANDROID_BINDER_BC_RELEASE ||
                   cmd == ANDROID_BINDER_BC_INCREFS ||
                   cmd == ANDROID_BINDER_BC_DECREFS) {
            if (len - payload_off < 4U) {
                return ANDROID_BINDER_PROTO_ERR_TRUNCATED;
            }
            off = payload_off + 4U;
        } else if (cmd == ANDROID_BINDER_BC_REGISTER_LOOPER ||
                   cmd == ANDROID_BINDER_BC_ENTER_LOOPER ||
                   cmd == ANDROID_BINDER_BC_EXIT_LOOPER) {
            off = payload_off;
        } else if (proto_bc_known_exact(ctx->abi, cmd)) {
            return ANDROID_BINDER_PROTO_ERR_UNSUPPORTED;
        } else {
            return ANDROID_BINDER_PROTO_ERR_BAD_COMMAND;
        }
        count++;
    }
    return 0;
}

static android_binder_protocol_t* proto_find_transaction_receiver_locked(
    android_binder_protocol_t* ctx, const android_binder_handle_t* core) {
    if (core->service_id == 0U && core->home_core == 0U &&
        g_context_managers[ctx->domain].in_use) {
        android_binder_protocol_t* receiver = proto_ctx_lookup_locked(
            g_context_managers[ctx->domain].owner_context_id);
        if (receiver && receiver->domain == ctx->domain &&
            proto_ctx_valid_locked(receiver)) {
            return receiver;
        }
    }
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_SERVICE_DOMAINS; i++) {
        proto_service_domain_t* sd = &g_service_domains[i];
        if (!sd->in_use || sd->service_id != core->service_id ||
            sd->domain != ctx->domain || sd->owner_context_id == 0U) {
            continue;
        }
        android_binder_protocol_t* receiver =
            proto_ctx_lookup_locked(sd->owner_context_id);
        if (receiver && receiver->domain == ctx->domain &&
            proto_ctx_valid_locked(receiver)) {
            return receiver;
        }
    }
    return NULL;
}

static int proto_plan_refs_available_locked(const proto_object_plan_t* plan,
                                            const proto_object_slot_t* obj,
                                            uint32_t add_strong,
                                            uint32_t add_weak) {
    uint32_t strong = obj->strong_refs;
    uint32_t weak = obj->weak_refs;
    for (uint32_t i = 0; i < plan->count; i++) {
        const proto_object_plan_entry_t* e = &plan->entries[i];
        if (e->object_id == obj->object_id) {
            if (!e->weak_only) {
                strong++;
            }
            weak++;
        }
    }
    if (add_strong > PROTO_MAX_OBJECT_REFS - strong) {
        return 0;
    }
    if (add_weak > PROTO_MAX_OBJECT_REFS - weak) {
        return 0;
    }
    return 1;
}

static int proto_plan_receiver_handle_locked(
    android_binder_protocol_t* receiver, const proto_object_plan_t* plan,
    uint32_t* out_slot, uint32_t* out_wire) {
    uint32_t slot = ANDROID_BINDER_PROTO_MAX_HANDLES;
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_HANDLES; i++) {
        if (receiver->handles[i].in_use) {
            continue;
        }
        int reserved = 0;
        for (uint32_t p = 0; p < plan->count; p++) {
            if (plan->entries[p].receiver_slot == (uint32_t)i) {
                reserved = 1;
                break;
            }
        }
        if (!reserved) {
            slot = (uint32_t)i;
            break;
        }
    }
    if (slot >= ANDROID_BINDER_PROTO_MAX_HANDLES) {
        return ANDROID_BINDER_PROTO_ERR_NO_SPACE;
    }
    uint32_t wire = 0U;
    uint32_t limit = ANDROID_BINDER_PROTO_MAX_HANDLES * 8U;
    for (uint32_t cand = 1U; cand <= limit; cand++) {
        if (proto_handle_find_locked(receiver, cand)) {
            continue;
        }
        int reserved = 0;
        for (uint32_t p = 0; p < plan->count; p++) {
            if (plan->entries[p].receiver_wire_handle == cand) {
                reserved = 1;
                break;
            }
        }
        if (!reserved) {
            wire = cand;
            break;
        }
    }
    if (wire == 0U) {
        return ANDROID_BINDER_PROTO_ERR_NO_SPACE;
    }
    *out_slot = slot;
    *out_wire = wire;
    return ANDROID_BINDER_PROTO_OK;
}

static int proto_translate_payload_locked(
    android_binder_protocol_t* ctx, android_binder_protocol_t* receiver,
    uint8_t* payload, const proto_txn_wire_t* w,
    const uint32_t* offsets, uint32_t offset_count,
    proto_object_plan_t* plan) {
    memset(plan, 0, sizeof(*plan));
    if (offset_count == 0U) {
        return ANDROID_BINDER_PROTO_OK;
    }
    if (!receiver || !proto_ctx_valid_locked(receiver) ||
        receiver->domain != ctx->domain) {
        proto_diag_inc(&ctx->diag.object_translation_rejections);
        return ANDROID_BINDER_PROTO_ERR_NOT_CONFIGURED;
    }
    plan->receiver = receiver;
    uint32_t ptr = proto_ptr_size(ctx->abi);
    for (uint32_t i = 0; i < offset_count; i++) {
        uint32_t off = offsets[i];
        uint32_t type = proto_rd32(payload + off);
        uint32_t flags = proto_rd32(payload + off + 4U);
        if (flags != 0U) {
            proto_diag_inc(&ctx->diag.object_translation_rejections);
            return ANDROID_BINDER_PROTO_ERR_UNSUPPORTED;
        }
        proto_object_slot_t* obj = NULL;
        int weak_only = 0;
        if (type == ANDROID_BINDER_TYPE_BINDER ||
            type == ANDROID_BINDER_TYPE_WEAK_BINDER) {
            uint64_t token = ptr == 8U ? proto_rd64(payload + off + 8U)
                                       : proto_rd32(payload + off + 8U);
            if (token > UINT32_MAX) {
                proto_diag_inc(&ctx->diag.object_translation_rejections);
                return ANDROID_BINDER_PROTO_ERR_MALFORMED;
            }
            obj = proto_object_lookup_locked((uint32_t)token);
            if (!obj) {
                proto_diag_inc(&ctx->diag.stale_object_rejections);
                proto_diag_inc(&ctx->diag.object_translation_rejections);
                return ANDROID_BINDER_PROTO_ERR_STALE_OBJECT;
            }
            if (obj->owner_context_id != ctx->context_id) {
                proto_diag_inc(&ctx->diag.unauthorized_ref_rejections);
                proto_diag_inc(&ctx->diag.object_translation_rejections);
                return ANDROID_BINDER_PROTO_ERR_ACCESS_DENIED;
            }
            if (obj->domain != ctx->domain) {
                proto_diag_inc(&ctx->diag.domain_rejections);
                proto_diag_inc(&ctx->diag.object_translation_rejections);
                return ANDROID_BINDER_PROTO_ERR_DOMAIN;
            }
            weak_only = type == ANDROID_BINDER_TYPE_WEAK_BINDER;
        } else if (type == ANDROID_BINDER_TYPE_HANDLE ||
                   type == ANDROID_BINDER_TYPE_WEAK_HANDLE) {
            uint32_t wire = proto_rd32(payload + off + 8U);
            android_binder_protocol_handle_t* h =
                proto_handle_find_locked(ctx, wire);
            if (!h) {
                proto_diag_inc(&ctx->diag.bad_handle_rejections);
                proto_diag_inc(&ctx->diag.object_translation_rejections);
                return ANDROID_BINDER_PROTO_ERR_BAD_HANDLE;
            }
            if (h->dead) {
                proto_diag_inc(&ctx->diag.stale_handle_rejections);
                proto_diag_inc(&ctx->diag.object_translation_rejections);
                return ANDROID_BINDER_PROTO_ERR_STALE_HANDLE;
            }
            if (h->domain != ctx->domain) {
                proto_diag_inc(&ctx->diag.domain_rejections);
                return ANDROID_BINDER_PROTO_ERR_DOMAIN;
            }
            weak_only = type == ANDROID_BINDER_TYPE_WEAK_HANDLE;
            if ((!weak_only && h->strong_refs == 0U) ||
                (weak_only && h->weak_refs == 0U)) {
                proto_diag_inc(&ctx->diag.stale_handle_rejections);
                proto_diag_inc(&ctx->diag.object_translation_rejections);
                return ANDROID_BINDER_PROTO_ERR_STALE_HANDLE;
            }
            obj = proto_object_lookup_locked(h->object_id);
            if (!obj) {
                proto_diag_inc(&ctx->diag.stale_object_rejections);
                proto_diag_inc(&ctx->diag.object_translation_rejections);
                return ANDROID_BINDER_PROTO_ERR_STALE_OBJECT;
            }
            if (obj->domain != ctx->domain) {
                proto_diag_inc(&ctx->diag.domain_rejections);
                return ANDROID_BINDER_PROTO_ERR_DOMAIN;
            }
        } else if (type == ANDROID_BINDER_TYPE_FD ||
                   type == ANDROID_BINDER_TYPE_FDA ||
                   type == ANDROID_BINDER_TYPE_PTR) {
            proto_diag_inc(&ctx->diag.object_translation_rejections);
            return ANDROID_BINDER_PROTO_ERR_UNSUPPORTED;
        } else {
            proto_diag_inc(&ctx->diag.object_translation_rejections);
            return ANDROID_BINDER_PROTO_ERR_MALFORMED;
        }

        if (plan->count >= ANDROID_BINDER_PROTO_MAX_TXN_OBJECTS) {
            proto_diag_inc(&ctx->diag.object_translation_rejections);
            return ANDROID_BINDER_PROTO_ERR_LIMIT;
        }
        uint32_t add_strong = weak_only ? 0U : 1U;
        if (!proto_plan_refs_available_locked(plan, obj, add_strong, 1U)) {
            proto_diag_inc(&ctx->diag.object_ref_overflow_rejections);
            proto_diag_inc(&ctx->diag.object_translation_rejections);
            return ANDROID_BINDER_PROTO_ERR_REF_OVERFLOW;
        }
        uint32_t slot = 0U;
        uint32_t wire = 0U;
        int hrc = proto_plan_receiver_handle_locked(receiver, plan, &slot,
                                                    &wire);
        if (hrc < 0) {
            proto_diag_inc(&ctx->diag.object_translation_rejections);
            return hrc;
        }
        proto_object_plan_entry_t* e = &plan->entries[plan->count++];
        e->object_offset = off;
        e->object_id = obj->object_id;
        e->receiver_slot = slot;
        e->receiver_wire_handle = wire;
        e->weak_only = weak_only;

        uint32_t new_type = weak_only ? ANDROID_BINDER_TYPE_WEAK_HANDLE
                                      : ANDROID_BINDER_TYPE_HANDLE;
        proto_wr32(payload + off, new_type);
        if (ptr == 8U) {
            proto_wr32(payload + off + 8U, wire);
            proto_wr32(payload + off + 12U, 0U);
            proto_wr64(payload + off + 16U, 0U);
        } else {
            proto_wr32(payload + off + 8U, wire);
            proto_wr32(payload + off + 12U, 0U);
        }
    }
    return ANDROID_BINDER_PROTO_OK;
}

static void proto_commit_object_plan_locked(const proto_object_plan_t* plan,
                                            android_binder_protocol_t* sender) {
    if (!plan->receiver || plan->count == 0U) {
        return;
    }
    android_binder_protocol_t* receiver = plan->receiver;
    for (uint32_t i = 0; i < plan->count; i++) {
        const proto_object_plan_entry_t* e = &plan->entries[i];
        proto_object_slot_t* obj = proto_object_lookup_locked(e->object_id);
        if (!obj) {
            continue;
        }
        android_binder_protocol_handle_t* h =
            &receiver->handles[e->receiver_slot];
        h->in_use = 1;
        h->dead = 0;
        h->wire_handle = e->receiver_wire_handle;
        h->core_handle = obj->core_handle;
        h->object_id = obj->object_id;
        h->domain = receiver->domain;
        h->strong_refs = e->weak_only ? 0U : 1U;
        h->weak_refs = 1U;
        obj->strong_refs += h->strong_refs;
        obj->weak_refs += h->weak_refs;
    }
    if (sender) {
        proto_diag_add(&sender->diag.object_translations, plan->count);
    }
}

static void proto_store_plan_offsets(const proto_object_plan_t* plan,
                                     uint32_t* out_count,
                                     uint32_t* out_offsets) {
    *out_count = plan->count;
    for (uint32_t i = 0; i < plan->count; i++) {
        out_offsets[i] = plan->entries[i].object_offset;
    }
}

static int proto_ref_op_locked(android_binder_protocol_t* ctx,
                               uint32_t wire_handle, uint32_t cmd) {
    android_binder_protocol_handle_t* h =
        proto_handle_find_locked(ctx, wire_handle);
    if (!h) {
        proto_diag_inc(&ctx->diag.bad_handle_rejections);
        return ANDROID_BINDER_PROTO_ERR_BAD_HANDLE;
    }
    if (h->dead) {
        proto_diag_inc(&ctx->diag.stale_handle_rejections);
        return ANDROID_BINDER_PROTO_ERR_STALE_HANDLE;
    }
    if (h->domain != ctx->domain) {
        proto_diag_inc(&ctx->diag.domain_rejections);
        return ANDROID_BINDER_PROTO_ERR_DOMAIN;
    }
    proto_object_slot_t* obj = proto_object_lookup_locked(h->object_id);
    if (!obj) {
        proto_diag_inc(&ctx->diag.stale_object_rejections);
        return ANDROID_BINDER_PROTO_ERR_STALE_OBJECT;
    }
    if (obj->domain != ctx->domain) {
        proto_diag_inc(&ctx->diag.domain_rejections);
        return ANDROID_BINDER_PROTO_ERR_DOMAIN;
    }

    if (cmd == ANDROID_BINDER_BC_ACQUIRE ||
        cmd == ANDROID_BINDER_BC_INCREFS) {
        int weak = cmd == ANDROID_BINDER_BC_INCREFS;
        uint32_t* hcount = weak ? &h->weak_refs : &h->strong_refs;
        uint32_t* ocount = weak ? &obj->weak_refs : &obj->strong_refs;
        if (*hcount >= PROTO_MAX_OBJECT_REFS ||
            *ocount >= PROTO_MAX_OBJECT_REFS) {
            proto_diag_inc(&ctx->diag.object_ref_overflow_rejections);
            return ANDROID_BINDER_PROTO_ERR_REF_OVERFLOW;
        }
        (*hcount)++;
        (*ocount)++;
        proto_diag_inc(&ctx->diag.object_ref_acquires);
        return ANDROID_BINDER_PROTO_OK;
    }

    int weak = cmd == ANDROID_BINDER_BC_DECREFS;
    uint32_t* hcount = weak ? &h->weak_refs : &h->strong_refs;
    uint32_t* ocount = weak ? &obj->weak_refs : &obj->strong_refs;
    if (*hcount == 0U) {
        proto_diag_inc(&ctx->diag.object_ref_underflow_rejections);
        return ANDROID_BINDER_PROTO_ERR_REF_UNDERFLOW;
    }
    (*hcount)--;
    if (*ocount > 0U) {
        (*ocount)--;
    }
    proto_diag_inc(&ctx->diag.object_ref_releases);
    if (h->strong_refs == 0U && h->weak_refs == 0U) {
        h->in_use = 0;
        h->dead = 0;
        h->wire_handle = 0U;
        h->object_id = 0U;
    }
    return ANDROID_BINDER_PROTO_OK;
}

static int proto_free_buffer_locked(android_binder_protocol_t* ctx,
                                    uint64_t user_addr) {
    if (!proto_ptr_ok(ctx, user_addr)) {
        proto_diag_inc(&ctx->diag.malformed_rejections);
        return ANDROID_BINDER_PROTO_ERR_MALFORMED;
    }
    proto_buffer_slot_t* b =
        proto_buffer_find_locked(ctx->context_id, user_addr);
    if (b) {
        b->in_use = 0;
        b->owner_context_id = 0U;
        b->thread_id = 0U;
        b->size = 0U;
        b->user_addr = 0U;
        proto_diag_inc(&ctx->diag.buffers_freed);
        return ANDROID_BINDER_PROTO_OK;
    }
    int other_owner = 0;
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_BUFFERS; i++) {
        if (g_buffers[i].in_use && g_buffers[i].user_addr == user_addr &&
            g_buffers[i].owner_context_id != ctx->context_id) {
            other_owner = 1;
            break;
        }
    }
    proto_diag_inc(&ctx->diag.buffer_release_rejections);
    if (other_owner) {
        proto_diag_inc(&ctx->diag.buffer_unauthorized_releases);
        return ANDROID_BINDER_PROTO_ERR_ACCESS_DENIED;
    }
    return ANDROID_BINDER_PROTO_ERR_BAD_BUFFER;
}

static int proto_looper_cmd_locked(android_binder_protocol_t* ctx,
                                   uint32_t thread_id, uint32_t cmd) {
    android_binder_protocol_thread_t* t =
        proto_thread_find_locked(ctx, thread_id);
    if (!t) {
        proto_diag_inc(&ctx->diag.looper_rejections);
        return ANDROID_BINDER_PROTO_ERR_INVALID_PARAM;
    }
    if (t->exited) {
        proto_diag_inc(&ctx->diag.looper_rejections);
        return ANDROID_BINDER_PROTO_ERR_THREAD_EXIT;
    }
    if (cmd == ANDROID_BINDER_BC_REGISTER_LOOPER) {
        if (thread_id == ANDROID_BINDER_PROTO_PRIMARY_THREAD_ID ||
            t->looper_state != ANDROID_BINDER_PROTO_LOOPER_NONE) {
            proto_diag_inc(&ctx->diag.looper_rejections);
            return ANDROID_BINDER_PROTO_ERR_LOOPER_STATE;
        }
        uint32_t limit = ctx->max_threads != 0U
                             ? ctx->max_threads
                             : ANDROID_BINDER_PROTO_MAX_THREAD_RECORDS;
        if (proto_active_loopers_locked(ctx) >= limit) {
            proto_diag_inc(&ctx->diag.thread_limit_rejections);
            proto_diag_inc(&ctx->diag.looper_rejections);
            return ANDROID_BINDER_PROTO_ERR_LIMIT;
        }
        t->looper_state = ANDROID_BINDER_PROTO_LOOPER_REGISTERED;
        proto_diag_inc(&ctx->diag.looper_registrations);
        return ANDROID_BINDER_PROTO_OK;
    }
    if (cmd == ANDROID_BINDER_BC_ENTER_LOOPER) {
        if (thread_id != ANDROID_BINDER_PROTO_PRIMARY_THREAD_ID ||
            t->looper_state != ANDROID_BINDER_PROTO_LOOPER_NONE) {
            proto_diag_inc(&ctx->diag.looper_rejections);
            return ANDROID_BINDER_PROTO_ERR_LOOPER_STATE;
        }
        t->looper_state = ANDROID_BINDER_PROTO_LOOPER_ENTERED;
        proto_diag_inc(&ctx->diag.looper_entries);
        return ANDROID_BINDER_PROTO_OK;
    }
    if (cmd == ANDROID_BINDER_BC_EXIT_LOOPER) {
        if (t->looper_state != ANDROID_BINDER_PROTO_LOOPER_REGISTERED &&
            t->looper_state != ANDROID_BINDER_PROTO_LOOPER_ENTERED) {
            proto_diag_inc(&ctx->diag.looper_rejections);
            return ANDROID_BINDER_PROTO_ERR_LOOPER_STATE;
        }
        proto_diag_inc(&ctx->diag.looper_exits);
        proto_thread_exit_locked(ctx, t);
        return ANDROID_BINDER_PROTO_OK;
    }
    proto_diag_inc(&ctx->diag.looper_rejections);
    return ANDROID_BINDER_PROTO_ERR_BAD_COMMAND;
}

static int proto_execute_write_locked(android_binder_protocol_t* ctx,
                                      uint32_t thread_id,
                                      const uint8_t* buf, uint32_t len,
                                      uint32_t* out_consumed) {
    uint32_t off = 0U;
    uint32_t txn_size = proto_txn_size(ctx->abi);
    uint32_t ptr = proto_ptr_size(ctx->abi);
    uint8_t payload[ANDROID_BINDER_INLINE_PAYLOAD_MAX];
    uint32_t free_buffer_cmd = proto_abi_is64(ctx->abi)
                                   ? ANDROID_BINDER_BC_FREE_BUFFER_64
                                   : ANDROID_BINDER_BC_FREE_BUFFER_32;

    while (off < len) {
        uint32_t cmd = proto_rd32(buf + off);

        if (cmd == proto_bc_transaction(ctx->abi) ||
            cmd == proto_bc_reply(ctx->abi)) {
            const uint8_t* txn_bytes = buf + off + 4U;
            proto_txn_wire_t w;
            proto_decode_txn(ctx->abi, txn_bytes, &w);

            if (cmd == proto_bc_transaction(ctx->abi)) {
                uint32_t payload_size = (uint32_t)w.data_size;
                if (payload_size > 0U) {
                    if (proto_copy_from(ctx, payload, w.data_buffer, payload_size) != 0) {
                        proto_note_fault(ctx);
                        *out_consumed = off;
                        return ANDROID_BINDER_PROTO_ERR_FAULT;
                    }
                }

                android_binder_handle_t core_handle;
                int rc = proto_resolve_wire_locked(ctx, w.handle, &core_handle);
                if (rc < 0) {
                    *out_consumed = off;
                    return rc;
                }

                if (ctx->pending_completions >= ANDROID_BINDER_PROTO_MAX_PENDING_COMPLETIONS) {
                    proto_diag_inc(&ctx->diag.queue_full_rejections);
                    *out_consumed = off;
                    return ANDROID_BINDER_PROTO_ERR_QUEUE_FULL;
                }

                int sync = (w.flags & ANDROID_BINDER_TRANSACTION_TF_ONE_WAY) == 0U;
                int pending_idx = -1;
                if (sync) {
                    pending_idx = proto_find_free_pending_call_locked();
                    if (pending_idx < 0) {
                        proto_diag_inc(&ctx->diag.queue_full_rejections);
                        *out_consumed = off;
                        return ANDROID_BINDER_PROTO_ERR_QUEUE_FULL;
                    }
                }

                uint32_t offsets[ANDROID_BINDER_PROTO_MAX_TXN_OBJECTS];
                uint32_t offset_count = 0U;
                int orc = proto_read_offset_table_locked(ctx, &w, offsets,
                                                         &offset_count);
                if (orc < 0) {
                    *out_consumed = off;
                    return orc;
                }
                proto_object_plan_t plan;
                memset(&plan, 0, sizeof(plan));
                if (offset_count > 0U) {
                    android_binder_protocol_t* receiver =
                        proto_find_transaction_receiver_locked(ctx, &core_handle);
                    int trc = proto_translate_payload_locked(
                        ctx, receiver, payload, &w, offsets, offset_count,
                        &plan);
                    if (trc < 0) {
                        *out_consumed = off;
                        return trc;
                    }
                }

                android_binder_transaction_t txn;
                memset(&txn, 0, sizeof(txn));
                txn.type = sync ? BINDER_TRANS_SYNC : BINDER_TRANS_ASYNC;
                txn.target = core_handle;
                txn.code = w.code;
                txn.flags = w.flags;
                txn.sender_pid = ctx->caller_pid;
                txn.sender_euid = ctx->caller_euid;
                txn.sender_sid = ctx->caller_sid;
                txn.payload_ptr = payload_size > 0U ? payload : NULL;
                txn.payload_size = payload_size;

                rc = android_binder_transact(&txn);
                if (rc < 0) {
                    int mapped = proto_map_core_error(rc);
                    if (mapped == ANDROID_BINDER_PROTO_ERR_STALE_HANDLE) {
                        proto_diag_inc(&ctx->diag.stale_handle_rejections);
                    } else if (mapped == ANDROID_BINDER_PROTO_ERR_BAD_HANDLE) {
                        proto_diag_inc(&ctx->diag.bad_handle_rejections);
                    } else if (mapped == ANDROID_BINDER_PROTO_ERR_ACCESS_DENIED) {
                        proto_diag_inc(&ctx->diag.access_denied_rejections);
                    } else if (mapped == ANDROID_BINDER_PROTO_ERR_QUEUE_FULL) {
                        proto_diag_inc(&ctx->diag.queue_full_rejections);
                    } else if (mapped == ANDROID_BINDER_PROTO_ERR_INVALID_PAYLOAD) {
                        proto_diag_inc(&ctx->diag.payload_limit_rejections);
                    } else if (mapped == ANDROID_BINDER_PROTO_ERR_MALFORMED) {
                        proto_diag_inc(&ctx->diag.malformed_rejections);
                    }
                    *out_consumed = off;
                    return mapped;
                }

                if (sync) {
                    proto_pending_call_t* p = &g_pending_calls[pending_idx];
                    memset(p, 0, sizeof(*p));
                    p->in_use = 1;
                    p->client_context_id = ctx->context_id;
                    p->token = g_next_call_token++;
                    if (g_next_call_token == 0U) {
                        g_next_call_token = 1U;
                    }
                    p->service_id = core_handle.service_id;
                    p->code = w.code;
                    p->sender_pid = ctx->caller_pid;
                    p->sender_sid = ctx->caller_sid;
                    p->target_generation = core_handle.generation;
                    p->delivered = 0;
                    proto_store_plan_offsets(&plan,
                                             &p->object_offsets_count,
                                             p->object_offsets);
                }
                proto_commit_object_plan_locked(&plan, ctx);

                ctx->pending_completions++;
                proto_diag_inc(&ctx->diag.transactions_sent);
                proto_diag_add(&ctx->diag.payload_copy_bytes, payload_size);
                off += 4U + txn_size;
            } else {
                if (!ctx->has_service) {
                    *out_consumed = off;
                    return ANDROID_BINDER_PROTO_ERR_NOT_CONFIGURED;
                }
                if (ctx->reply_stack_count == 0U) {
                    proto_diag_inc(&ctx->diag.duplicate_replies_rejected);
                    *out_consumed = off;
                    return ANDROID_BINDER_PROTO_ERR_NO_PENDING_CALL;
                }
                int frame_idx = -1;
                for (uint32_t i = ctx->reply_stack_count; i > 0U; i--) {
                    android_binder_protocol_reply_frame_t* f =
                        &ctx->reply_stack[i - 1U];
                    if (f->active && f->thread_id == thread_id) {
                        frame_idx = (int)(i - 1U);
                        break;
                    }
                }
                if (frame_idx < 0) {
                    proto_diag_inc(&ctx->diag.duplicate_replies_rejected);
                    *out_consumed = off;
                    return ANDROID_BINDER_PROTO_ERR_NO_PENDING_CALL;
                }
                android_binder_protocol_reply_frame_t* frame =
                    &ctx->reply_stack[frame_idx];
                proto_pending_call_t* pending =
                    proto_find_pending_token_locked(frame->call_token);
                if (!pending || !pending->in_use || !frame->active) {
                    proto_remove_frame_at_locked(ctx, (uint32_t)frame_idx);
                    proto_diag_inc(&ctx->diag.late_replies_rejected);
                    *out_consumed = off;
                    return ANDROID_BINDER_PROTO_ERR_NO_PENDING_CALL;
                }
                android_binder_protocol_t* client =
                    proto_ctx_lookup_locked(pending->client_context_id);
                if (!client || !proto_ctx_valid_locked(client)) {
                    proto_remove_frame_at_locked(ctx, (uint32_t)frame_idx);
                    pending->in_use = 0;
                    pending->delivered = 0;
                    proto_diag_inc(&ctx->diag.late_replies_rejected);
                    *out_consumed = off;
                    return ANDROID_BINDER_PROTO_ERR_NO_PENDING_CALL;
                }
                if (client->reply_count >= ANDROID_BINDER_PROTO_MAX_PENDING_REPLIES) {
                    proto_diag_inc(&ctx->diag.queue_full_rejections);
                    *out_consumed = off;
                    return ANDROID_BINDER_PROTO_ERR_QUEUE_FULL;
                }
                if (ctx->pending_completions >= ANDROID_BINDER_PROTO_MAX_PENDING_COMPLETIONS) {
                    proto_diag_inc(&ctx->diag.queue_full_rejections);
                    *out_consumed = off;
                    return ANDROID_BINDER_PROTO_ERR_QUEUE_FULL;
                }

                uint32_t payload_size = (uint32_t)w.data_size;
                if (payload_size > 0U) {
                    if (proto_copy_from(ctx, payload, w.data_buffer, payload_size) != 0) {
                        proto_note_fault(ctx);
                        *out_consumed = off;
                        return ANDROID_BINDER_PROTO_ERR_FAULT;
                    }
                }

                uint32_t offsets[ANDROID_BINDER_PROTO_MAX_TXN_OBJECTS];
                uint32_t offset_count = 0U;
                int orc = proto_read_offset_table_locked(ctx, &w, offsets,
                                                         &offset_count);
                if (orc < 0) {
                    *out_consumed = off;
                    return orc;
                }
                proto_object_plan_t plan;
                memset(&plan, 0, sizeof(plan));
                if (offset_count > 0U) {
                    int trc = proto_translate_payload_locked(
                        ctx, client, payload, &w, offsets, offset_count,
                        &plan);
                    if (trc < 0) {
                        *out_consumed = off;
                        return trc;
                    }
                }

                android_binder_transaction_t reply_txn;
                memset(&reply_txn, 0, sizeof(reply_txn));
                reply_txn.type = BINDER_REPLY_SYNC;
                reply_txn.target = ctx->self_handle;
                reply_txn.code = w.code;
                reply_txn.flags = 0U;
                reply_txn.sender_pid = ctx->caller_pid;
                reply_txn.sender_euid = ctx->caller_euid;
                reply_txn.sender_sid = ctx->caller_sid;
                reply_txn.payload_ptr = payload_size > 0U ? payload : NULL;
                reply_txn.payload_size = payload_size;

                int rc = android_binder_reply(&reply_txn);
                if (rc < 0) {
                    int mapped = proto_map_core_error(rc);
                    if (mapped == ANDROID_BINDER_PROTO_ERR_ACCESS_DENIED) {
                        proto_diag_inc(&ctx->diag.access_denied_rejections);
                    }
                    *out_consumed = off;
                    return mapped;
                }

                android_binder_transaction_t delivered;
                uint8_t delivered_payload[ANDROID_BINDER_INLINE_PAYLOAD_MAX];
                rc = android_binder_dequeue(ctx->self_handle.home_core, 1,
                                            &delivered, delivered_payload,
                                            sizeof(delivered_payload));
                if (rc < 0) {
                    *out_consumed = off;
                    return proto_map_core_error(rc);
                }

                android_binder_protocol_reply_entry_t* slot =
                    &client->replies[client->reply_tail];
                slot->txn = delivered;
                if (delivered.payload_size > 0U) {
                    if (delivered.payload_size > sizeof(slot->payload)) {
                        *out_consumed = off;
                        return ANDROID_BINDER_PROTO_ERR_PAYLOAD_LIMIT;
                    }
                    for (uint32_t i = 0; i < delivered.payload_size; i++) {
                        slot->payload[i] = delivered_payload[i];
                    }
                    slot->txn.payload_ptr = slot->payload;
                } else {
                    slot->txn.payload_ptr = NULL;
                }
                proto_store_plan_offsets(&plan, &slot->object_offsets_count,
                                         slot->object_offsets);
                proto_commit_object_plan_locked(&plan, ctx);

                client->reply_tail =
                    (client->reply_tail + 1U) % ANDROID_BINDER_PROTO_MAX_PENDING_REPLIES;
                client->reply_count++;

                proto_remove_frame_at_locked(ctx, (uint32_t)frame_idx);
                pending->in_use = 0;
                pending->delivered = 0;
                pending->object_offsets_count = 0U;
                ctx->pending_completions++;
                proto_diag_inc(&ctx->diag.replies_sent);
                proto_diag_add(&ctx->diag.payload_copy_bytes, payload_size);
                off += 4U + txn_size;
            }
        } else if (cmd == free_buffer_cmd) {
            uint64_t addr = ptr == 8U ? proto_rd64(buf + off + 4U)
                                      : proto_rd32(buf + off + 4U);
            int frc = proto_free_buffer_locked(ctx, addr);
            if (frc < 0) {
                *out_consumed = off;
                return frc;
            }
            off += 4U + ptr;
        } else if (cmd == ANDROID_BINDER_BC_ACQUIRE ||
                   cmd == ANDROID_BINDER_BC_RELEASE ||
                   cmd == ANDROID_BINDER_BC_INCREFS ||
                   cmd == ANDROID_BINDER_BC_DECREFS) {
            uint32_t wire_handle = proto_rd32(buf + off + 4U);
            int rrc = proto_ref_op_locked(ctx, wire_handle, cmd);
            if (rrc < 0) {
                *out_consumed = off;
                return rrc;
            }
            off += 4U + 4U;
        } else if (cmd == ANDROID_BINDER_BC_REGISTER_LOOPER ||
                   cmd == ANDROID_BINDER_BC_ENTER_LOOPER ||
                   cmd == ANDROID_BINDER_BC_EXIT_LOOPER) {
            int lrc = proto_looper_cmd_locked(ctx, thread_id, cmd);
            if (lrc < 0) {
                *out_consumed = off;
                return lrc;
            }
            off += 4U;
        } else {
            *out_consumed = off;
            return ANDROID_BINDER_PROTO_ERR_BAD_COMMAND;
        }
    }

    *out_consumed = off;
    return 0;
}

typedef struct {
    uint32_t completions_used;
    uint32_t dead_used;
    uint32_t failed_used;
    uint32_t replies_used;
    uint32_t core_tx_used;
    int core_pending_index;
    uint32_t thread_id;
    uint32_t buffer_count;
    proto_planned_buffer_t buffers[ANDROID_BINDER_PROTO_MAX_READ_BUFFERS];
} proto_read_plan_t;

static uint32_t proto_payload_pad(uint32_t payload_size,
                                  uint32_t offsets_count, uint32_t ptr) {
    if (offsets_count == 0U) {
        return proto_align4(payload_size);
    }
    return (payload_size + ptr - 1U) & ~(ptr - 1U);
}

static int proto_plan_add_buffer_locked(android_binder_protocol_t* ctx,
                                        proto_read_plan_t* plan,
                                        uint64_t user_addr, uint32_t size) {
    if (plan->buffer_count >= ANDROID_BINDER_PROTO_MAX_READ_BUFFERS) {
        proto_diag_inc(&ctx->diag.buffer_limit_rejections);
        return ANDROID_BINDER_PROTO_ERR_NO_SPACE;
    }
    if (proto_buffer_addr_in_use_locked(ctx->context_id, user_addr)) {
        proto_diag_inc(&ctx->diag.buffer_limit_rejections);
        return ANDROID_BINDER_PROTO_ERR_NO_SPACE;
    }
    for (uint32_t i = 0; i < plan->buffer_count; i++) {
        if (plan->buffers[i].user_addr == user_addr) {
            proto_diag_inc(&ctx->diag.buffer_limit_rejections);
            return ANDROID_BINDER_PROTO_ERR_NO_SPACE;
        }
    }
    if (plan->buffer_count >= proto_free_buffer_slots_locked()) {
        proto_diag_inc(&ctx->diag.buffer_limit_rejections);
        return ANDROID_BINDER_PROTO_ERR_NO_SPACE;
    }
    plan->buffers[plan->buffer_count].user_addr = user_addr;
    plan->buffers[plan->buffer_count].size = size;
    plan->buffer_count++;
    return ANDROID_BINDER_PROTO_OK;
}

static void proto_copy_offsets_out(android_binder_abi_t abi, uint8_t* dst,
                                   const uint32_t* offsets, uint32_t count) {
    if (proto_abi_is64(abi)) {
        for (uint32_t i = 0; i < count; i++) {
            proto_wr64(dst + i * 8U, offsets[i]);
        }
    } else {
        for (uint32_t i = 0; i < count; i++) {
            proto_wr32(dst + i * 4U, offsets[i]);
        }
    }
}

static int proto_build_read_locked(android_binder_protocol_t* ctx,
                                   uint32_t thread_id,
                                   uint64_t read_buffer,
                                   uint64_t read_size,
                                   uint32_t* out_bytes,
                                   proto_read_plan_t* plan) {
    uint8_t* out = ctx->read_buf;
    uint32_t bytes = 0U;
    uint32_t txn_size = proto_txn_size(ctx->abi);
    uint32_t ptr = proto_ptr_size(ctx->abi);

    memset(plan, 0, sizeof(*plan));
    plan->core_pending_index = -1;
    plan->thread_id = thread_id;

    while (plan->completions_used < ctx->pending_completions) {
        if ((uint64_t)bytes + 4U > read_size) {
            if (bytes == 0U) {
                proto_diag_inc(&ctx->diag.output_full_rejections);
                return ANDROID_BINDER_PROTO_ERR_OUTPUT_FULL;
            }
            *out_bytes = bytes;
            return 0;
        }
        proto_wr32(out + bytes, ANDROID_BINDER_BR_TRANSACTION_COMPLETE);
        bytes += 4U;
        plan->completions_used++;
    }

    while (plan->dead_used < ctx->pending_dead_replies) {
        if ((uint64_t)bytes + 4U > read_size) {
            if (bytes == 0U) {
                proto_diag_inc(&ctx->diag.output_full_rejections);
                return ANDROID_BINDER_PROTO_ERR_OUTPUT_FULL;
            }
            *out_bytes = bytes;
            return 0;
        }
        proto_wr32(out + bytes, ANDROID_BINDER_BR_DEAD_REPLY);
        bytes += 4U;
        plan->dead_used++;
    }

    while (plan->failed_used < ctx->pending_failed_replies) {
        if ((uint64_t)bytes + 4U > read_size) {
            if (bytes == 0U) {
                proto_diag_inc(&ctx->diag.output_full_rejections);
                return ANDROID_BINDER_PROTO_ERR_OUTPUT_FULL;
            }
            *out_bytes = bytes;
            return 0;
        }
        proto_wr32(out + bytes, ANDROID_BINDER_BR_FAILED_REPLY);
        bytes += 4U;
        plan->failed_used++;
    }

    while (plan->replies_used < ctx->reply_count) {
        android_binder_protocol_reply_entry_t* entry =
            &ctx->replies[(ctx->reply_head + plan->replies_used) %
                          ANDROID_BINDER_PROTO_MAX_PENDING_REPLIES];
        uint32_t payload_size = entry->txn.payload_size;
        uint32_t offsets_count = entry->object_offsets_count;
        uint32_t offsets_size = offsets_count * ptr;
        uint32_t pad = proto_payload_pad(payload_size, offsets_count, ptr);
        uint32_t required = 4U + txn_size + pad + offsets_size;
        if ((uint64_t)bytes + required > read_size) {
            if (bytes == 0U) {
                proto_diag_inc(&ctx->diag.output_full_rejections);
                return ANDROID_BINDER_PROTO_ERR_OUTPUT_FULL;
            }
            *out_bytes = bytes;
            return 0;
        }
        uint32_t payload_off = bytes + 4U + txn_size;
        uint64_t payload_addr = read_buffer + payload_off;
        uint64_t offsets_addr = payload_addr + pad;
        if (payload_addr < read_buffer || offsets_addr < payload_addr) {
            return ANDROID_BINDER_PROTO_ERR_OVERFLOW;
        }
        int brc = proto_plan_add_buffer_locked(ctx, plan, payload_addr,
                                               payload_size);
        if (brc < 0) {
            *out_bytes = bytes;
            return brc;
        }
        proto_wr32(out + bytes, proto_br_reply(ctx->abi));
        proto_encode_txn(ctx->abi, out + bytes + 4U, 0U, entry->txn.code,
                         entry->txn.flags, entry->txn.sender_pid,
                         entry->txn.sender_euid, payload_size, payload_addr,
                         offsets_size, offsets_count > 0U ? offsets_addr : 0U);
        if (payload_size > 0U) {
            for (uint32_t i = 0; i < payload_size; i++) {
                out[payload_off + i] = entry->payload[i];
            }
        }
        for (uint32_t i = payload_size; i < pad; i++) {
            out[payload_off + i] = 0U;
        }
        if (offsets_count > 0U) {
            proto_copy_offsets_out(ctx->abi, out + payload_off + pad,
                                   entry->object_offsets, offsets_count);
        }
        bytes += required;
        plan->replies_used++;
    }

    if (ctx->has_service) {
        android_binder_transaction_t txn;
        uint8_t payload[ANDROID_BINDER_INLINE_PAYLOAD_MAX];
        int prc = android_binder_peek(ctx->home_core, 0, &txn, payload, sizeof(payload));
        if (prc == 0 && txn.target.service_id == ctx->self_handle.service_id &&
            txn.target.home_core == ctx->home_core) {
            int pending_idx = -1;
            if (txn.type == BINDER_TRANS_SYNC) {
                pending_idx = proto_find_deliverable_pending_call_locked(&txn);
                if (pending_idx < 0) {
                    /* Origin client exited; drop the stale queued transaction. */
                    android_binder_transaction_t dropped;
                    uint8_t dropped_payload[ANDROID_BINDER_INLINE_PAYLOAD_MAX];
                    if (android_binder_dequeue(ctx->home_core, 0, &dropped,
                                               dropped_payload,
                                               sizeof(dropped_payload)) == 0) {
                        proto_diag_inc(&ctx->diag.pending_calls_cancelled);
                    }
                    *out_bytes = bytes;
                    return 0;
                }
                if (ctx->reply_stack_count >= ANDROID_BINDER_PROTO_MAX_REPLY_STACK) {
                    proto_diag_inc(&ctx->diag.queue_full_rejections);
                    return ANDROID_BINDER_PROTO_ERR_QUEUE_FULL;
                }
            }
            uint32_t payload_size = txn.payload_size;
            uint32_t offsets_count = 0U;
            uint32_t offsets[ANDROID_BINDER_PROTO_MAX_TXN_OBJECTS];
            if (pending_idx >= 0) {
                proto_pending_call_t* pending = &g_pending_calls[pending_idx];
                offsets_count = pending->object_offsets_count;
                for (uint32_t i = 0; i < offsets_count; i++) {
                    offsets[i] = pending->object_offsets[i];
                }
            }
            uint32_t offsets_size = offsets_count * ptr;
            uint32_t pad = proto_payload_pad(payload_size, offsets_count, ptr);
            uint32_t required = 4U + txn_size + pad + offsets_size;
            if ((uint64_t)bytes + required > read_size) {
                if (bytes == 0U) {
                    proto_diag_inc(&ctx->diag.output_full_rejections);
                    return ANDROID_BINDER_PROTO_ERR_OUTPUT_FULL;
                }
                *out_bytes = bytes;
                return 0;
            }
            uint32_t payload_off = bytes + 4U + txn_size;
            uint64_t payload_addr = read_buffer + payload_off;
            uint64_t offsets_addr = payload_addr + pad;
            if (payload_addr < read_buffer || offsets_addr < payload_addr) {
                return ANDROID_BINDER_PROTO_ERR_OVERFLOW;
            }
            int brc = proto_plan_add_buffer_locked(ctx, plan, payload_addr,
                                                   payload_size);
            if (brc < 0) {
                *out_bytes = bytes;
                return brc;
            }
            proto_wr32(out + bytes, proto_br_transaction(ctx->abi));
            proto_encode_txn(ctx->abi, out + bytes + 4U, 0U, txn.code,
                             txn.flags, (uint32_t)txn.sender_pid,
                             txn.sender_euid, payload_size, payload_addr,
                             offsets_size, offsets_count > 0U ? offsets_addr : 0U);
            if (payload_size > 0U) {
                for (uint32_t i = 0; i < payload_size; i++) {
                    out[payload_off + i] = payload[i];
                }
            }
            for (uint32_t i = payload_size; i < pad; i++) {
                out[payload_off + i] = 0U;
            }
            if (offsets_count > 0U) {
                proto_copy_offsets_out(ctx->abi, out + payload_off + pad,
                                       offsets, offsets_count);
            }
            bytes += required;
            plan->core_tx_used = 1U;
            plan->core_pending_index = pending_idx;
        } else if (prc < 0 && prc != ANDROID_BINDER_ERR_EMPTY) {
            return proto_map_core_error(prc);
        }
    }

    *out_bytes = bytes;
    return 0;
}

static int proto_commit_read_locked(android_binder_protocol_t* ctx,
                                    const proto_read_plan_t* plan) {
    for (uint32_t i = 0; i < plan->buffer_count; i++) {
        proto_buffer_slot_t* b = NULL;
        for (size_t s = 0; s < ANDROID_BINDER_PROTO_MAX_BUFFERS; s++) {
            if (!g_buffers[s].in_use) {
                b = &g_buffers[s];
                break;
            }
        }
        if (!b) {
            proto_diag_inc(&ctx->diag.buffer_limit_rejections);
            return ANDROID_BINDER_PROTO_ERR_NO_SPACE;
        }
        b->in_use = 1;
        b->owner_context_id = ctx->context_id;
        b->thread_id = plan->thread_id;
        b->size = plan->buffers[i].size;
        b->user_addr = plan->buffers[i].user_addr;
        proto_diag_inc(&ctx->diag.buffers_allocated);
    }
    if (plan->completions_used > 0U) {
        ctx->pending_completions -= plan->completions_used;
        proto_diag_add(&ctx->diag.completions_emitted, plan->completions_used);
    }
    if (plan->dead_used > 0U) {
        ctx->pending_dead_replies -= plan->dead_used;
        proto_diag_add(&ctx->diag.dead_replies_delivered, plan->dead_used);
    }
    if (plan->failed_used > 0U) {
        ctx->pending_failed_replies -= plan->failed_used;
        proto_diag_add(&ctx->diag.failed_replies_delivered, plan->failed_used);
    }
    if (plan->replies_used > 0U) {
        ctx->reply_head = (ctx->reply_head + plan->replies_used) %
                          ANDROID_BINDER_PROTO_MAX_PENDING_REPLIES;
        ctx->reply_count -= plan->replies_used;
        proto_diag_add(&ctx->diag.replies_delivered, plan->replies_used);
    }
    if (plan->core_tx_used != 0U) {
        android_binder_transaction_t txn;
        uint8_t payload[ANDROID_BINDER_INLINE_PAYLOAD_MAX];
        int rc = android_binder_dequeue(ctx->home_core, 0, &txn, payload, sizeof(payload));
        if (rc < 0) {
            return proto_map_core_error(rc);
        }
        if (plan->core_pending_index >= 0) {
            proto_pending_call_t* pending =
                &g_pending_calls[plan->core_pending_index];
            if (!pending->in_use ||
                pending->client_context_id == 0U ||
                !proto_ctx_lookup_locked(pending->client_context_id)) {
                pending->in_use = 0;
                proto_diag_inc(&ctx->diag.pending_calls_cancelled);
                return ANDROID_BINDER_PROTO_ERR_CORE;
            }
            if (ctx->reply_stack_count >= ANDROID_BINDER_PROTO_MAX_REPLY_STACK) {
                proto_diag_inc(&ctx->diag.queue_full_rejections);
                return ANDROID_BINDER_PROTO_ERR_QUEUE_FULL;
            }
            pending->delivered = 1;
            android_binder_protocol_reply_frame_t* frame =
                &ctx->reply_stack[ctx->reply_stack_count++];
            frame->client_context_id = pending->client_context_id;
            frame->call_token = pending->token;
            frame->thread_id = plan->thread_id;
            frame->active = 1;
        }
        proto_diag_inc(&ctx->diag.transactions_delivered);
    }
    return 0;
}

static int proto_write_bwr_locked(android_binder_protocol_t* ctx, uint64_t arg,
                                  const proto_bwr_wire_t* bwr) {
    uint8_t raw[ANDROID_BINDER_BWR_SIZE_64];
    uint32_t size = proto_bwr_size(ctx->abi);
    proto_encode_bwr(ctx->abi, raw, bwr);
    if (proto_copy_to(ctx, arg, raw, size) != 0) {
        proto_note_fault(ctx);
        return ANDROID_BINDER_PROTO_ERR_FAULT;
    }
    return 0;
}

static int proto_handle_write_read_locked(android_binder_protocol_t* ctx,
                                          uint32_t thread_id,
                                          uint64_t arg) {
    uint32_t bwr_size = proto_bwr_size(ctx->abi);
    uint8_t raw[ANDROID_BINDER_BWR_SIZE_64];
    proto_bwr_wire_t bwr;

    proto_diag_inc(&ctx->diag.write_reads);
    if (!proto_ptr_ok(ctx, arg)) {
        proto_diag_inc(&ctx->diag.malformed_rejections);
        return arg == 0U ? ANDROID_BINDER_PROTO_ERR_MALFORMED
                         : ANDROID_BINDER_PROTO_ERR_OVERFLOW;
    }
    if (!proto_range_ok(ctx, arg, bwr_size)) {
        proto_diag_inc(&ctx->diag.malformed_rejections);
        return ANDROID_BINDER_PROTO_ERR_OVERFLOW;
    }
    if (proto_copy_from(ctx, raw, arg, bwr_size) != 0) {
        proto_note_fault(ctx);
        return ANDROID_BINDER_PROTO_ERR_FAULT;
    }
    proto_decode_bwr(ctx->abi, raw, &bwr);

    if (bwr.write_size > ANDROID_BINDER_PROTO_MAX_BUFFER ||
        bwr.read_size > ANDROID_BINDER_PROTO_MAX_BUFFER) {
        proto_diag_inc(&ctx->diag.footprint_limit_rejections);
        return ANDROID_BINDER_PROTO_ERR_LIMIT;
    }
    if (bwr.write_size > 0U) {
        if (bwr.write_buffer == 0U) {
            proto_diag_inc(&ctx->diag.malformed_rejections);
            return ANDROID_BINDER_PROTO_ERR_MALFORMED;
        }
        if (!proto_range_ok(ctx, bwr.write_buffer, bwr.write_size)) {
            proto_diag_inc(&ctx->diag.malformed_rejections);
            return ANDROID_BINDER_PROTO_ERR_OVERFLOW;
        }
    }
    if (bwr.read_size > 0U) {
        if (bwr.read_buffer == 0U) {
            proto_diag_inc(&ctx->diag.malformed_rejections);
            return ANDROID_BINDER_PROTO_ERR_MALFORMED;
        }
        if (!proto_range_ok(ctx, bwr.read_buffer, bwr.read_size)) {
            proto_diag_inc(&ctx->diag.malformed_rejections);
            return ANDROID_BINDER_PROTO_ERR_OVERFLOW;
        }
    }

    if (bwr.write_size > 0U) {
        if (proto_copy_from(ctx, ctx->write_buf, bwr.write_buffer,
                            (size_t)bwr.write_size) != 0) {
            proto_note_fault(ctx);
            return ANDROID_BINDER_PROTO_ERR_FAULT;
        }
        int vrc = proto_validate_write_stream_locked(ctx, ctx->write_buf,
                                                     (uint32_t)bwr.write_size);
        if (vrc < 0) {
            if (vrc == ANDROID_BINDER_PROTO_ERR_MALFORMED ||
                vrc == ANDROID_BINDER_PROTO_ERR_BAD_COMMAND ||
                vrc == ANDROID_BINDER_PROTO_ERR_TRUNCATED ||
                vrc == ANDROID_BINDER_PROTO_ERR_OVERFLOW) {
                proto_diag_inc(&ctx->diag.malformed_rejections);
            } else if (vrc == ANDROID_BINDER_PROTO_ERR_UNSUPPORTED) {
                proto_diag_inc(&ctx->diag.unsupported_rejections);
            }
            return vrc;
        }
    }

    uint32_t write_consumed = 0U;
    if (bwr.write_size > 0U) {
        int erc = proto_execute_write_locked(ctx, thread_id, ctx->write_buf,
                                             (uint32_t)bwr.write_size,
                                             &write_consumed);
        if (erc < 0) {
            bwr.write_consumed = write_consumed;
            bwr.read_consumed = 0U;
            int wrc = proto_write_bwr_locked(ctx, arg, &bwr);
            return wrc < 0 ? wrc : erc;
        }
        write_consumed = (uint32_t)bwr.write_size;
    }

    proto_read_plan_t plan;
    memset(&plan, 0, sizeof(plan));
    plan.core_pending_index = -1;
    plan.thread_id = thread_id;
    uint32_t read_consumed = 0U;

    if (bwr.read_size > 0U) {
        uint32_t out_bytes = 0U;
        int brc = proto_build_read_locked(ctx, thread_id, bwr.read_buffer,
                                          bwr.read_size, &out_bytes, &plan);
        if (brc < 0) {
            bwr.write_consumed = write_consumed;
            bwr.read_consumed = 0U;
            int wrc = proto_write_bwr_locked(ctx, arg, &bwr);
            return wrc < 0 ? wrc : brc;
        }
        if (out_bytes > 0U) {
            if (proto_copy_to(ctx, bwr.read_buffer, ctx->read_buf,
                              out_bytes) != 0) {
                proto_note_fault(ctx);
                bwr.write_consumed = write_consumed;
                bwr.read_consumed = 0U;
                (void)proto_write_bwr_locked(ctx, arg, &bwr);
                return ANDROID_BINDER_PROTO_ERR_FAULT;
            }
            read_consumed = out_bytes;
        }
    }

    bwr.write_consumed = write_consumed;
    bwr.read_consumed = read_consumed;
    int wrc = proto_write_bwr_locked(ctx, arg, &bwr);
    if (wrc < 0) {
        return wrc;
    }

    if (read_consumed > 0U) {
        int crc = proto_commit_read_locked(ctx, &plan);
        if (crc < 0) {
            return crc;
        }
    }
    return ANDROID_BINDER_PROTO_OK;
}

static int proto_handle_set_max_threads_locked(android_binder_protocol_t* ctx,
                                               uint64_t arg) {
    if (!proto_ptr_ok(ctx, arg)) {
        proto_diag_inc(&ctx->diag.malformed_rejections);
        return arg == 0U ? ANDROID_BINDER_PROTO_ERR_MALFORMED
                         : ANDROID_BINDER_PROTO_ERR_OVERFLOW;
    }
    uint8_t raw[4];
    if (proto_copy_from(ctx, raw, arg, sizeof(raw)) != 0) {
        proto_note_fault(ctx);
        return ANDROID_BINDER_PROTO_ERR_FAULT;
    }
    uint32_t max_threads = proto_rd32(raw);
    if (max_threads > ANDROID_BINDER_PROTO_MAX_THREADS) {
        proto_diag_inc(&ctx->diag.footprint_limit_rejections);
        return ANDROID_BINDER_PROTO_ERR_LIMIT;
    }
    ctx->max_threads = max_threads;
    return ANDROID_BINDER_PROTO_OK;
}

static int proto_handle_set_context_mgr_locked(android_binder_protocol_t* ctx) {
    int authorized = ctx->caller_sid == ANDROID_SEC_SID_SERVICEMANAGER ||
                     ctx->caller_sid == ANDROID_SEC_SID_INIT ||
                     ctx->caller_sid == ANDROID_SEC_SID_KERNEL;
    if (!authorized) {
        proto_diag_inc(&ctx->diag.context_mgr_rejections);
        proto_diag_inc(&ctx->diag.access_denied_rejections);
        return ANDROID_BINDER_PROTO_ERR_ACCESS_DENIED;
    }
    if (!ctx->has_service) {
        return ANDROID_BINDER_PROTO_ERR_NOT_CONFIGURED;
    }
    if (g_context_managers[ctx->domain].in_use) {
        proto_diag_inc(&ctx->diag.context_mgr_rejections);
        return ANDROID_BINDER_PROTO_ERR_BUSY;
    }
    g_context_managers[ctx->domain].in_use = 1;
    g_context_managers[ctx->domain].handle = ctx->self_handle;
    g_context_managers[ctx->domain].owner_context_id = ctx->context_id;
    ctx->is_context_manager = 1;
    return ANDROID_BINDER_PROTO_OK;
}

static int proto_handle_version_locked(android_binder_protocol_t* ctx, uint64_t arg) {
    if (!proto_ptr_ok(ctx, arg)) {
        proto_diag_inc(&ctx->diag.malformed_rejections);
        return arg == 0U ? ANDROID_BINDER_PROTO_ERR_MALFORMED
                         : ANDROID_BINDER_PROTO_ERR_OVERFLOW;
    }
    uint8_t raw[ANDROID_BINDER_VERSION_SIZE_UAPI];
    uint32_t version = proto_abi_is64(ctx->abi)
                           ? ANDROID_BINDER_PROTO_VERSION_64
                           : ANDROID_BINDER_PROTO_VERSION_32;
    proto_wr32(raw, version);
    if (proto_copy_to(ctx, arg, raw, sizeof(raw)) != 0) {
        proto_note_fault(ctx);
        return ANDROID_BINDER_PROTO_ERR_FAULT;
    }
    return ANDROID_BINDER_PROTO_OK;
}

static int proto_ioctl_locked(android_binder_protocol_t* ctx,
                              uint32_t thread_id, uint64_t cmd, uint64_t arg) {
    if (!proto_ctx_valid_locked(ctx)) {
        return ANDROID_BINDER_PROTO_ERR_STALE_CONTEXT;
    }
    android_binder_protocol_thread_t* thread =
        proto_thread_find_locked(ctx, thread_id);
    if (!thread) {
        return ANDROID_BINDER_PROTO_ERR_INVALID_PARAM;
    }
    if (thread->exited) {
        return ANDROID_BINDER_PROTO_ERR_THREAD_EXIT;
    }

    proto_diag_inc(&ctx->diag.ioctls_total);
    proto_note_abi_request(ctx);

    if (cmd > UINT32_MAX) {
        proto_diag_inc(&ctx->diag.malformed_rejections);
        return ANDROID_BINDER_PROTO_ERR_BAD_COMMAND;
    }
    uint32_t c = (uint32_t)cmd;
    uint32_t bwr_cmd = proto_abi_is64(ctx->abi)
                           ? (uint32_t)ANDROID_BINDER_CMD_WRITE_READ_64
                           : (uint32_t)ANDROID_BINDER_CMD_WRITE_READ_32;

    if (c == bwr_cmd) {
        return proto_handle_write_read_locked(ctx, thread_id, arg);
    }
    if (c == (uint32_t)ANDROID_BINDER_CMD_SET_MAX_THREADS) {
        return proto_handle_set_max_threads_locked(ctx, arg);
    }
    if (c == (uint32_t)ANDROID_BINDER_CMD_SET_CONTEXT_MGR) {
        return proto_handle_set_context_mgr_locked(ctx);
    }
    if (c == (uint32_t)ANDROID_BINDER_CMD_THREAD_EXIT) {
        proto_thread_exit_locked(ctx, thread);
        return ANDROID_BINDER_PROTO_OK;
    }
    if (c == (uint32_t)ANDROID_BINDER_CMD_VERSION) {
        return proto_handle_version_locked(ctx, arg);
    }
    if (proto_ioctl_known_unsupported(ctx->abi, c)) {
        proto_diag_inc(&ctx->diag.unsupported_rejections);
        return ANDROID_BINDER_PROTO_ERR_UNSUPPORTED;
    }
    proto_diag_inc(&ctx->diag.malformed_rejections);
    return ANDROID_BINDER_PROTO_ERR_BAD_COMMAND;
}

static int proto_close_locked(android_binder_protocol_t* ctx, int process_exit) {
    if (!ctx) {
        return ANDROID_BINDER_PROTO_ERR_INVALID_PARAM;
    }
    if (ctx->magic == PROTO_MAGIC_DEAD || ctx->closed != 0) {
        return ANDROID_BINDER_PROTO_OK;
    }
    if (!proto_ctx_valid_locked(ctx)) {
        return ANDROID_BINDER_PROTO_ERR_STALE_CONTEXT;
    }

    uint32_t context_id = ctx->context_id;

    /* Release retained transaction buffers owned by this context. */
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_BUFFERS; i++) {
        proto_buffer_slot_t* b = &g_buffers[i];
        if (b->in_use && b->owner_context_id == context_id) {
            b->in_use = 0;
            b->owner_context_id = 0U;
            b->thread_id = 0U;
            b->size = 0U;
            b->user_addr = 0U;
            proto_diag_inc(&ctx->diag.buffers_released_on_context_exit);
        }
    }

    /* Destroy local objects owned by this context and fail their clients. */
    for (;;) {
        proto_object_slot_t* owned = NULL;
        for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_OBJECTS; i++) {
            if (g_objects[i].in_use &&
                g_objects[i].owner_context_id == context_id) {
                owned = &g_objects[i];
                break;
            }
        }
        if (!owned) {
            break;
        }
        proto_object_destroy_locked(owned, 1);
    }

    /* Cancel pending calls sent by this context. */
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_PENDING_CALLS; i++) {
        proto_pending_call_t* p = &g_pending_calls[i];
        if (p->in_use && p->client_context_id == context_id) {
            proto_remove_frame_by_token_everywhere_locked(p->token);
            p->in_use = 0;
            p->delivered = 0;
            p->object_offsets_count = 0U;
            proto_diag_inc(&ctx->diag.pending_calls_cancelled);
        }
    }

    /* Cancel queued core transactions sent by this client. */
    uint32_t core_cancelled = 0U;
    (void)android_binder_cancel_transactions_by_sender(
        ctx->caller_pid, ctx->caller_sid, &core_cancelled);

    proto_clear_context_manager_for_owner_locked(context_id);
    proto_service_domains_remove_owner_locked(context_id);

    /* Release handle references held by this context. */
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_HANDLES; i++) {
        android_binder_protocol_handle_t* h = &ctx->handles[i];
        if (h->in_use && !h->dead) {
            proto_object_slot_t* obj =
                proto_object_lookup_locked(h->object_id);
            if (obj) {
                if (obj->strong_refs >= h->strong_refs) {
                    obj->strong_refs -= h->strong_refs;
                } else {
                    obj->strong_refs = 0U;
                }
                if (obj->weak_refs >= h->weak_refs) {
                    obj->weak_refs -= h->weak_refs;
                } else {
                    obj->weak_refs = 0U;
                }
            }
        }
        memset(h, 0, sizeof(*h));
    }
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_PENDING_REPLIES; i++) {
        ctx->replies[i].txn.payload_ptr = NULL;
        ctx->replies[i].txn.payload_size = 0U;
        ctx->replies[i].object_offsets_count = 0U;
    }
    ctx->reply_head = 0U;
    ctx->reply_tail = 0U;
    ctx->reply_count = 0U;
    ctx->pending_completions = 0U;
    ctx->pending_dead_replies = 0U;
    ctx->pending_failed_replies = 0U;
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_THREAD_RECORDS; i++) {
        ctx->threads[i].in_use = 0;
        ctx->threads[i].exited = 1;
        ctx->threads[i].looper_state = ANDROID_BINDER_PROTO_LOOPER_EXITED;
    }
    ctx->is_context_manager = 0;
    ctx->has_service = 0;
    ctx->self_object_id = 0U;
    ctx->self_handle.service_id = 0U;
    ctx->self_handle.home_core = 0U;
    ctx->self_handle.generation = 0U;
    ctx->self_handle.rights_flags = 0U;

    ctx->closed = 1;
    ctx->process_exited = process_exit ? 1 : 0;
    proto_diag_inc(&ctx->diag.context_closes);
    if (process_exit) {
        proto_diag_inc(&ctx->diag.process_exits);
    }

    uint32_t slot = ctx->registry_slot;
    if (slot < ANDROID_BINDER_PROTO_MAX_CONTEXTS &&
        g_contexts[slot].in_use && g_contexts[slot].ctx == ctx &&
        g_contexts[slot].context_id == context_id) {
        g_contexts[slot].in_use = 0;
        g_contexts[slot].ctx = NULL;
    }
    ctx->context_id = 0U;
    ctx->context_generation = 0U;
    ctx->magic = PROTO_MAGIC_DEAD;
    return ANDROID_BINDER_PROTO_OK;
}

/* ---- Public API (protocol try-lock held across each call) ---- */

int android_binder_protocol_init(android_binder_protocol_t* ctx,
                                 const android_binder_protocol_config_t* cfg) {
    if (!proto_trylock()) {
        return ANDROID_BINDER_PROTO_ERR_BUSY;
    }
    int rc = ANDROID_BINDER_PROTO_OK;
    if (!ctx || !cfg) {
        rc = ANDROID_BINDER_PROTO_ERR_INVALID_PARAM;
        goto done;
    }
    if (!proto_abi_valid(cfg->abi)) {
        rc = ANDROID_BINDER_PROTO_ERR_BAD_ABI;
        goto done;
    }
    if (cfg->domain >= ANDROID_BINDER_DOMAIN_MAX) {
        rc = ANDROID_BINDER_PROTO_ERR_BAD_DOMAIN;
        goto done;
    }
    if (cfg->caller_sid == ANDROID_SEC_SID_INVALID ||
        cfg->caller_sid >= ANDROID_SEC_SID_MAX) {
        rc = ANDROID_BINDER_PROTO_ERR_ACCESS_DENIED;
        goto done;
    }
    if (cfg->caller_pid == 0U ||
        cfg->home_core >= ANDROID_BINDER_MAX_CORES ||
        !cfg->copy.from_user || !cfg->copy.to_user) {
        rc = ANDROID_BINDER_PROTO_ERR_INVALID_PARAM;
        goto done;
    }
    if (proto_ctx_valid_locked(ctx)) {
        rc = ANDROID_BINDER_PROTO_ERR_BUSY;
        goto done;
    }

    uint32_t slot = ANDROID_BINDER_PROTO_MAX_CONTEXTS;
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_CONTEXTS; i++) {
        if (!g_contexts[i].in_use) {
            slot = (uint32_t)i;
            break;
        }
    }
    if (slot >= ANDROID_BINDER_PROTO_MAX_CONTEXTS) {
        rc = ANDROID_BINDER_PROTO_ERR_NO_SPACE;
        goto done;
    }

    for (size_t i = 0; i < sizeof(*ctx); i++) {
        ((uint8_t*)ctx)[i] = 0U;
    }
    ctx->magic = PROTO_MAGIC_ACTIVE;
    ctx->abi = cfg->abi;
    ctx->domain = cfg->domain;
    ctx->caller_sid = cfg->caller_sid;
    ctx->caller_pid = cfg->caller_pid;
    ctx->caller_euid = cfg->caller_euid;
    ctx->home_core = cfg->home_core;
    ctx->copy = cfg->copy;
    ctx->registry_slot = slot;

    uint32_t generation = g_contexts[slot].generation + 1U;
    if (generation == 0U || generation > PROTO_MAX_CTX_GENERATION) {
        generation = 1U;
    }
    g_contexts[slot].generation = generation;
    g_contexts[slot].context_id = proto_ctx_id_encode(slot, generation);
    g_contexts[slot].ctx = ctx;
    g_contexts[slot].in_use = 1;

    ctx->context_generation = generation;
    ctx->context_id = g_contexts[slot].context_id;

    ctx->threads[0].in_use = 1;
    ctx->threads[0].thread_id = ANDROID_BINDER_PROTO_PRIMARY_THREAD_ID;
    ctx->threads[0].looper_state = ANDROID_BINDER_PROTO_LOOPER_NONE;
    ctx->threads[0].exited = 0;

done:
    proto_unlock();
    return rc;
}

int android_binder_protocol_ioctl_thread(android_binder_protocol_t* ctx,
                                         uint32_t thread_id,
                                         uint64_t cmd, uint64_t arg) {
    if (!proto_trylock()) {
        return ANDROID_BINDER_PROTO_ERR_BUSY;
    }
    int rc = proto_ioctl_locked(ctx, thread_id, cmd, arg);
    proto_unlock();
    return rc;
}

int android_binder_protocol_ioctl(android_binder_protocol_t* ctx,
                                  uint64_t cmd, uint64_t arg) {
    return android_binder_protocol_ioctl_thread(
        ctx, ANDROID_BINDER_PROTO_PRIMARY_THREAD_ID, cmd, arg);
}

int android_binder_protocol_thread_register(android_binder_protocol_t* ctx,
                                            uint32_t thread_id,
                                            uint32_t* out_token) {
    if (!proto_trylock()) {
        return ANDROID_BINDER_PROTO_ERR_BUSY;
    }
    int rc = ANDROID_BINDER_PROTO_OK;
    if (!proto_ctx_valid_locked(ctx) || thread_id == 0U) {
        rc = ANDROID_BINDER_PROTO_ERR_INVALID_PARAM;
        goto done;
    }
    android_binder_protocol_thread_t* slot =
        proto_thread_find_locked(ctx, thread_id);
    if (slot && !slot->exited) {
        rc = ANDROID_BINDER_PROTO_ERR_BUSY;
        goto done;
    }
    uint32_t limit = ctx->max_threads != 0U
                         ? ctx->max_threads
                         : ANDROID_BINDER_PROTO_MAX_THREAD_RECORDS;
    if (proto_active_threads_locked(ctx) >= limit) {
        proto_diag_inc(&ctx->diag.thread_limit_rejections);
        rc = ANDROID_BINDER_PROTO_ERR_LIMIT;
        goto done;
    }
    if (!slot) {
        for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_THREAD_RECORDS; i++) {
            if (!ctx->threads[i].in_use || ctx->threads[i].exited) {
                slot = &ctx->threads[i];
                break;
            }
        }
    }
    if (!slot) {
        rc = ANDROID_BINDER_PROTO_ERR_NO_SPACE;
        goto done;
    }
    slot->in_use = 1;
    slot->thread_id = thread_id;
    slot->looper_state = ANDROID_BINDER_PROTO_LOOPER_NONE;
    slot->exited = 0;
    proto_diag_inc(&ctx->diag.thread_registrations);
    if (out_token) {
        *out_token = thread_id;
    }
done:
    proto_unlock();
    return rc;
}

int android_binder_protocol_thread_exit(android_binder_protocol_t* ctx,
                                        uint32_t thread_id) {
    if (!proto_trylock()) {
        return ANDROID_BINDER_PROTO_ERR_BUSY;
    }
    int rc = ANDROID_BINDER_PROTO_OK;
    if (!proto_ctx_valid_locked(ctx) || thread_id == 0U) {
        rc = ANDROID_BINDER_PROTO_ERR_INVALID_PARAM;
        goto done;
    }
    android_binder_protocol_thread_t* thread =
        proto_thread_find_locked(ctx, thread_id);
    if (!thread) {
        rc = ANDROID_BINDER_PROTO_ERR_INVALID_PARAM;
        goto done;
    }
    if (thread->exited) {
        rc = ANDROID_BINDER_PROTO_ERR_THREAD_EXIT;
        goto done;
    }
    proto_thread_exit_locked(ctx, thread);
done:
    proto_unlock();
    return rc;
}

int android_binder_protocol_close(android_binder_protocol_t* ctx) {
    if (!proto_trylock()) {
        return ANDROID_BINDER_PROTO_ERR_BUSY;
    }
    int rc = proto_close_locked(ctx, 0);
    proto_unlock();
    return rc;
}

int android_binder_protocol_destroy(android_binder_protocol_t* ctx) {
    return android_binder_protocol_close(ctx);
}

int android_binder_protocol_process_exit(android_binder_protocol_t* ctx) {
    if (!proto_trylock()) {
        return ANDROID_BINDER_PROTO_ERR_BUSY;
    }
    int rc = proto_close_locked(ctx, 1);
    proto_unlock();
    return rc;
}

int android_binder_protocol_notify_process_exit(uint32_t pid) {
    if (!proto_trylock()) {
        return ANDROID_BINDER_PROTO_ERR_BUSY;
    }
    int closed = 0;
    if (pid != 0U) {
        for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_CONTEXTS; i++) {
            if (!g_contexts[i].in_use || !g_contexts[i].ctx) {
                continue;
            }
            android_binder_protocol_t* c = g_contexts[i].ctx;
            if (c->magic == PROTO_MAGIC_ACTIVE && !c->closed &&
                c->caller_pid == pid) {
                if (proto_close_locked(c, 1) == ANDROID_BINDER_PROTO_OK) {
                    closed++;
                }
            }
        }
    }
    proto_unlock();
    return closed;
}

int android_binder_protocol_is_active(const android_binder_protocol_t* ctx) {
    if (!proto_trylock()) {
        return 0;
    }
    int active = proto_ctx_valid_locked(ctx) ? 1 : 0;
    proto_unlock();
    return active;
}

uint32_t android_binder_protocol_context_id(const android_binder_protocol_t* ctx) {
    if (!proto_trylock()) {
        return 0U;
    }
    uint32_t id = proto_ctx_valid_locked(ctx) ? ctx->context_id : 0U;
    proto_unlock();
    return id;
}

android_binder_protocol_t* android_binder_protocol_context_lookup(uint32_t context_id) {
    if (!proto_trylock()) {
        return NULL;
    }
    android_binder_protocol_t* ctx = proto_ctx_lookup_locked(context_id);
    proto_unlock();
    return ctx;
}

uint32_t android_binder_protocol_active_context_count(void) {
    if (!proto_trylock()) {
        return 0U;
    }
    uint32_t count = proto_active_context_count_locked();
    proto_unlock();
    return count;
}

int android_binder_protocol_bind_handle(android_binder_protocol_t* ctx,
                                        uint32_t wire_handle,
                                        const android_binder_handle_t* core_handle) {
    if (!proto_trylock()) {
        return ANDROID_BINDER_PROTO_ERR_BUSY;
    }
    int rc = ANDROID_BINDER_PROTO_OK;
    if (!proto_ctx_valid_locked(ctx) || !core_handle) {
        rc = !core_handle ? ANDROID_BINDER_PROTO_ERR_INVALID_PARAM
                          : ANDROID_BINDER_PROTO_ERR_STALE_CONTEXT;
        goto done;
    }
    if (wire_handle == 0U) {
        rc = ANDROID_BINDER_PROTO_ERR_INVALID_PARAM;
        goto done;
    }
    if (core_handle->home_core >= ANDROID_BINDER_MAX_CORES) {
        rc = ANDROID_BINDER_PROTO_ERR_MALFORMED;
        goto done;
    }

    android_binder_protocol_handle_t* free_slot = NULL;
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_HANDLES; i++) {
        if (ctx->handles[i].in_use &&
            ctx->handles[i].wire_handle == wire_handle) {
            if (ctx->handles[i].dead) {
                free_slot = &ctx->handles[i];
                continue;
            }
            rc = ANDROID_BINDER_PROTO_ERR_BUSY;
            goto done;
        }
        if (!ctx->handles[i].in_use && !free_slot) {
            free_slot = &ctx->handles[i];
        }
    }
    if (!free_slot) {
        rc = ANDROID_BINDER_PROTO_ERR_NO_SPACE;
        goto done;
    }

    int drc = proto_service_domain_register_locked(ctx, core_handle->service_id, 0);
    if (drc < 0) {
        rc = drc;
        goto done;
    }
    int orc = ANDROID_BINDER_PROTO_OK;
    proto_object_slot_t* obj = proto_object_get_or_create_locked(
        ctx, core_handle, 0U, 1, &orc);
    if (!obj) {
        rc = orc;
        goto done;
    }
    if (obj->strong_refs >= PROTO_MAX_OBJECT_REFS ||
        obj->weak_refs >= PROTO_MAX_OBJECT_REFS) {
        proto_diag_inc(&ctx->diag.object_ref_overflow_rejections);
        rc = ANDROID_BINDER_PROTO_ERR_REF_OVERFLOW;
        goto done;
    }

    memset(free_slot, 0, sizeof(*free_slot));
    free_slot->in_use = 1;
    free_slot->wire_handle = wire_handle;
    free_slot->core_handle = *core_handle;
    free_slot->object_id = obj->object_id;
    free_slot->strong_refs = 1U;
    free_slot->weak_refs = 1U;
    free_slot->domain = ctx->domain;
    obj->strong_refs++;
    obj->weak_refs++;
done:
    proto_unlock();
    return rc;
}

int android_binder_protocol_set_service(android_binder_protocol_t* ctx,
                                        const android_binder_handle_t* service_handle) {
    if (!proto_trylock()) {
        return ANDROID_BINDER_PROTO_ERR_BUSY;
    }
    int rc = ANDROID_BINDER_PROTO_OK;
    if (!proto_ctx_valid_locked(ctx) || !service_handle) {
        rc = !service_handle ? ANDROID_BINDER_PROTO_ERR_INVALID_PARAM
                             : ANDROID_BINDER_PROTO_ERR_STALE_CONTEXT;
        goto done;
    }
    if (service_handle->home_core >= ANDROID_BINDER_MAX_CORES ||
        service_handle->home_core != ctx->home_core) {
        rc = ANDROID_BINDER_PROTO_ERR_INVALID_PARAM;
        goto done;
    }
    int drc = proto_service_domain_register_locked(ctx, service_handle->service_id, 1);
    if (drc < 0) {
        rc = drc;
        goto done;
    }
    int orc = ANDROID_BINDER_PROTO_OK;
    proto_object_slot_t* obj = proto_object_get_or_create_locked(
        ctx, service_handle, ctx->context_id, 1, &orc);
    if (!obj) {
        rc = orc;
        goto done;
    }
    ctx->has_service = 1;
    ctx->self_handle = *service_handle;
    ctx->self_object_id = obj->object_id;
done:
    proto_unlock();
    return rc;
}

int android_binder_protocol_register_object(android_binder_protocol_t* ctx,
                                            const android_binder_handle_t* core_handle,
                                            uint32_t* out_object_id) {
    if (!proto_trylock()) {
        return ANDROID_BINDER_PROTO_ERR_BUSY;
    }
    int rc = ANDROID_BINDER_PROTO_OK;
    if (!proto_ctx_valid_locked(ctx) || !core_handle || !out_object_id) {
        rc = ANDROID_BINDER_PROTO_ERR_INVALID_PARAM;
        goto done;
    }
    if (core_handle->home_core >= ANDROID_BINDER_MAX_CORES) {
        rc = ANDROID_BINDER_PROTO_ERR_MALFORMED;
        goto done;
    }
    int orc = ANDROID_BINDER_PROTO_OK;
    proto_object_slot_t* obj = proto_object_get_or_create_locked(
        ctx, core_handle, ctx->context_id, 0, &orc);
    if (!obj) {
        rc = orc;
        goto done;
    }
    *out_object_id = obj->object_id;
done:
    proto_unlock();
    return rc;
}

int android_binder_protocol_destroy_object(android_binder_protocol_t* ctx,
                                           uint32_t object_id) {
    if (!proto_trylock()) {
        return ANDROID_BINDER_PROTO_ERR_BUSY;
    }
    int rc = ANDROID_BINDER_PROTO_OK;
    if (!proto_ctx_valid_locked(ctx)) {
        rc = ANDROID_BINDER_PROTO_ERR_STALE_CONTEXT;
        goto done;
    }
    proto_object_slot_t* obj = proto_object_lookup_locked(object_id);
    if (!obj) {
        proto_diag_inc(&ctx->diag.stale_object_rejections);
        rc = ANDROID_BINDER_PROTO_ERR_STALE_OBJECT;
        goto done;
    }
    if (obj->owner_context_id != ctx->context_id) {
        proto_diag_inc(&ctx->diag.unauthorized_ref_rejections);
        rc = ANDROID_BINDER_PROTO_ERR_ACCESS_DENIED;
        goto done;
    }
    proto_object_destroy_locked(obj, 1);
done:
    proto_unlock();
    return rc;
}

int android_binder_protocol_object_query(uint32_t object_id,
                                         uint32_t* out_owner_context_id,
                                         uint32_t* out_strong_refs,
                                         uint32_t* out_weak_refs) {
    if (!proto_trylock()) {
        return ANDROID_BINDER_PROTO_ERR_BUSY;
    }
    proto_object_slot_t* obj = proto_object_lookup_locked(object_id);
    if (!obj) {
        proto_unlock();
        return ANDROID_BINDER_PROTO_ERR_STALE_OBJECT;
    }
    if (out_owner_context_id) {
        *out_owner_context_id = obj->owner_context_id;
    }
    if (out_strong_refs) {
        *out_strong_refs = obj->strong_refs;
    }
    if (out_weak_refs) {
        *out_weak_refs = obj->weak_refs;
    }
    proto_unlock();
    return ANDROID_BINDER_PROTO_OK;
}

int android_binder_protocol_handle_query(android_binder_protocol_t* ctx,
                                         uint32_t wire_handle,
                                         uint32_t* out_object_id,
                                         uint32_t* out_strong_refs,
                                         uint32_t* out_weak_refs) {
    if (!proto_trylock()) {
        return ANDROID_BINDER_PROTO_ERR_BUSY;
    }
    int rc = ANDROID_BINDER_PROTO_OK;
    if (!proto_ctx_valid_locked(ctx)) {
        rc = ANDROID_BINDER_PROTO_ERR_STALE_CONTEXT;
        goto done;
    }
    android_binder_protocol_handle_t* h =
        proto_handle_find_locked(ctx, wire_handle);
    if (!h) {
        rc = ANDROID_BINDER_PROTO_ERR_BAD_HANDLE;
        goto done;
    }
    if (h->dead) {
        rc = ANDROID_BINDER_PROTO_ERR_STALE_HANDLE;
        goto done;
    }
    if (out_object_id) {
        *out_object_id = h->object_id;
    }
    if (out_strong_refs) {
        *out_strong_refs = h->strong_refs;
    }
    if (out_weak_refs) {
        *out_weak_refs = h->weak_refs;
    }
done:
    proto_unlock();
    return rc;
}

int android_binder_protocol_thread_state(android_binder_protocol_t* ctx,
                                         uint32_t thread_id,
                                         uint32_t* out_state) {
    if (!proto_trylock()) {
        return ANDROID_BINDER_PROTO_ERR_BUSY;
    }
    int rc = ANDROID_BINDER_PROTO_OK;
    if (!proto_ctx_valid_locked(ctx) || !out_state || thread_id == 0U) {
        rc = ANDROID_BINDER_PROTO_ERR_INVALID_PARAM;
        goto done;
    }
    android_binder_protocol_thread_t* t =
        proto_thread_find_locked(ctx, thread_id);
    if (!t) {
        rc = ANDROID_BINDER_PROTO_ERR_INVALID_PARAM;
        goto done;
    }
    *out_state = t->looper_state;
done:
    proto_unlock();
    return rc;
}

void android_binder_get_protocol_diagnostics(const android_binder_protocol_t* ctx,
                                             android_binder_protocol_diagnostics_t* out) {
    if (!out) {
        return;
    }
    if (!ctx || !proto_trylock()) {
        for (size_t i = 0; i < sizeof(*out); i++) {
            ((uint8_t*)out)[i] = 0U;
        }
        return;
    }
    *out = ctx->diag;
    if (ctx->magic == PROTO_MAGIC_ACTIVE && !ctx->closed) {
        out->pending_completions = ctx->pending_completions;
        out->pending_replies = ctx->reply_count;
        out->reply_stack_depth = ctx->reply_stack_count;
        out->active_threads = proto_active_threads_locked(ctx);
    }
    out->active_contexts = proto_active_context_count_locked();
    out->active_objects = proto_active_object_count_locked();
    out->active_buffers = proto_active_buffer_count_locked();
    out->active_strong_refs = proto_object_ref_total_locked(1);
    out->active_weak_refs = proto_object_ref_total_locked(0);
    if (ctx->magic == PROTO_MAGIC_ACTIVE && !ctx->closed) {
        out->active_loopers = proto_active_loopers_locked(ctx);
    }
    proto_unlock();
}

void android_binder_protocol_reset(void) {
    if (!proto_trylock()) {
        return;
    }
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_PENDING_CALLS; i++) {
        g_pending_calls[i].in_use = 0;
    }
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_SERVICE_DOMAINS; i++) {
        g_service_domains[i].in_use = 0;
        g_service_domains[i].owner_context_id = 0U;
    }
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_OBJECTS; i++) {
        if (g_objects[i].in_use) {
            uint32_t generation = g_objects[i].generation + 1U;
            if (generation == 0U || generation > PROTO_MAX_OBJECT_GENERATION) {
                generation = 1U;
            }
            g_objects[i].generation = generation;
        }
        g_objects[i].in_use = 0;
        g_objects[i].object_id = 0U;
        g_objects[i].owner_context_id = 0U;
        g_objects[i].strong_refs = 0U;
        g_objects[i].weak_refs = 0U;
    }
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_BUFFERS; i++) {
        g_buffers[i].in_use = 0;
        g_buffers[i].owner_context_id = 0U;
        g_buffers[i].user_addr = 0U;
        g_buffers[i].size = 0U;
    }
    for (size_t i = 0; i < ANDROID_BINDER_DOMAIN_MAX; i++) {
        g_context_managers[i].in_use = 0;
        g_context_managers[i].owner_context_id = 0U;
    }
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_CONTEXTS; i++) {
        if (g_contexts[i].in_use) {
            uint32_t generation = g_contexts[i].generation + 1U;
            if (generation == 0U || generation > PROTO_MAX_CTX_GENERATION) {
                generation = 1U;
            }
            g_contexts[i].generation = generation;
        }
        g_contexts[i].in_use = 0;
        g_contexts[i].ctx = NULL;
        g_contexts[i].context_id = 0U;
    }
    g_next_call_token = 1U;
    proto_unlock();
}

void android_binder_protocol_notify_service_destroyed(uint32_t service_id) {
    if (!proto_trylock()) {
        return;
    }
    for (;;) {
        proto_object_slot_t* obj = NULL;
        for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_OBJECTS; i++) {
            if (g_objects[i].in_use &&
                g_objects[i].core_handle.service_id == service_id) {
                obj = &g_objects[i];
                break;
            }
        }
        if (!obj) {
            break;
        }
        proto_object_destroy_locked(obj, 0);
    }
    android_binder_protocol_t* owner = NULL;
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_CONTEXTS; i++) {
        if (!g_contexts[i].in_use || !g_contexts[i].ctx) {
            continue;
        }
        android_binder_protocol_t* c = g_contexts[i].ctx;
        if (c->magic == PROTO_MAGIC_ACTIVE && !c->closed &&
            c->has_service && c->self_handle.service_id == service_id) {
            owner = c;
            break;
        }
    }
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_PENDING_CALLS; i++) {
        proto_pending_call_t* p = &g_pending_calls[i];
        if (p->in_use && p->service_id == service_id) {
            proto_fail_pending_token_locked(p->token, 1, 0U, owner);
        }
    }
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_CONTEXTS; i++) {
        if (!g_contexts[i].in_use || !g_contexts[i].ctx) {
            continue;
        }
        android_binder_protocol_t* c = g_contexts[i].ctx;
        if (c->magic != PROTO_MAGIC_ACTIVE || c->closed) {
            continue;
        }
        if (c->has_service && c->self_handle.service_id == service_id) {
            c->has_service = 0;
            c->is_context_manager = 0;
            c->reply_stack_count = 0U;
        }
    }
    if (service_id != 0U) {
        proto_service_domains_remove_service_locked(service_id);
    }
    for (size_t d = 0; d < ANDROID_BINDER_DOMAIN_MAX; d++) {
        if (g_context_managers[d].in_use &&
            g_context_managers[d].handle.service_id == service_id) {
            android_binder_protocol_t* mgr =
                proto_ctx_lookup_locked(g_context_managers[d].owner_context_id);
            if (mgr) {
                mgr->is_context_manager = 0;
            }
            g_context_managers[d].in_use = 0;
            g_context_managers[d].owner_context_id = 0U;
        }
    }
    proto_unlock();
}

uint32_t android_binder_protocol_static_state_bytes(void) {
    return (uint32_t)(sizeof(g_pending_calls) +
                      sizeof(g_service_domains) +
                      sizeof(g_context_managers) +
                      sizeof(g_contexts) +
                      sizeof(g_objects) +
                      sizeof(g_buffers) +
                      sizeof(g_next_call_token) +
                      sizeof(g_proto_lock));
}
