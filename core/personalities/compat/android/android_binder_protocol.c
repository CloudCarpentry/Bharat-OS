#include "compat/android/android_binder_protocol.h"
#include <stddef.h>
#include <stdint.h>

#define PROTO_MAGIC_ACTIVE 0x42494E44U /* "BIND" */
#define PROTO_MAGIC_DEAD   0x4445444EU /* "DEDN" */
#define PROTO_CTX_SLOT_MASK 0xFFU
#define PROTO_MAX_CTX_GENERATION 0x00FFFFFFU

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

static proto_pending_call_t g_pending_calls[ANDROID_BINDER_PROTO_MAX_PENDING_CALLS];
static proto_service_domain_t g_service_domains[ANDROID_BINDER_PROTO_MAX_SERVICE_DOMAINS];
static proto_context_manager_t g_context_managers[ANDROID_BINDER_DOMAIN_MAX];
static proto_context_slot_t g_contexts[ANDROID_BINDER_PROTO_MAX_CONTEXTS];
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
                             uint64_t data_size, uint64_t data_buffer) {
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
        proto_wr64(p + 40, 0U);
        proto_wr64(p + 48, data_buffer);
        proto_wr64(p + 56, 0U);
    } else {
        proto_wr32(p + 0, handle);
        proto_wr32(p + 8, code);
        proto_wr32(p + 12, flags);
        proto_wr32(p + 16, sender_pid);
        proto_wr32(p + 20, sender_euid);
        proto_wr32(p + 24, (uint32_t)data_size);
        proto_wr32(p + 28, 0U);
        proto_wr32(p + 32, (uint32_t)data_buffer);
        proto_wr32(p + 36, 0U);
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
    if (actor) {
        proto_diag_inc(&actor->diag.pending_calls_cancelled);
    }
}

static void proto_thread_exit_locked(android_binder_protocol_t* ctx,
                                     android_binder_protocol_thread_t* thread) {
    thread->exited = 1;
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

    if (w->offsets_size != 0U) {
        if ((w->offsets_size % ptr) != 0U) {
            return ANDROID_BINDER_PROTO_ERR_MALFORMED;
        }
        if (w->data_offsets == 0U ||
            !proto_range_ok(ctx, w->data_offsets, w->offsets_size)) {
            return ANDROID_BINDER_PROTO_ERR_OVERFLOW;
        }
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
    return 0;
}

static int proto_validate_write_stream_locked(android_binder_protocol_t* ctx,
                                              const uint8_t* buf, uint32_t len) {
    uint32_t off = 0U;
    uint32_t count = 0U;
    uint32_t txn_size = proto_txn_size(ctx->abi);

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
        } else if (proto_bc_known_exact(ctx->abi, cmd)) {
            return ANDROID_BINDER_PROTO_ERR_UNSUPPORTED;
        } else {
            return ANDROID_BINDER_PROTO_ERR_BAD_COMMAND;
        }
        count++;
    }
    return 0;
}

static int proto_execute_write_locked(android_binder_protocol_t* ctx,
                                      uint32_t thread_id,
                                      const uint8_t* buf, uint32_t len,
                                      uint32_t* out_consumed) {
    uint32_t off = 0U;
    uint32_t txn_size = proto_txn_size(ctx->abi);
    uint8_t payload[ANDROID_BINDER_INLINE_PAYLOAD_MAX];

    while (off < len) {
        uint32_t cmd = proto_rd32(buf + off);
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

            android_binder_transaction_t txn;
            for (size_t i = 0; i < sizeof(txn); i++) {
                ((uint8_t*)&txn)[i] = 0U;
            }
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
            }

            ctx->pending_completions++;
            proto_diag_inc(&ctx->diag.transactions_sent);
            proto_diag_add(&ctx->diag.payload_copy_bytes, payload_size);
            off += 4U + txn_size;
        } else if (cmd == proto_bc_reply(ctx->abi)) {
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

            android_binder_transaction_t reply_txn;
            for (size_t i = 0; i < sizeof(reply_txn); i++) {
                ((uint8_t*)&reply_txn)[i] = 0U;
            }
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
            client->reply_tail =
                (client->reply_tail + 1U) % ANDROID_BINDER_PROTO_MAX_PENDING_REPLIES;
            client->reply_count++;

            proto_remove_frame_at_locked(ctx, (uint32_t)frame_idx);
            pending->in_use = 0;
            pending->delivered = 0;
            ctx->pending_completions++;
            proto_diag_inc(&ctx->diag.replies_sent);
            proto_diag_add(&ctx->diag.payload_copy_bytes, payload_size);
            off += 4U + txn_size;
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
} proto_read_plan_t;

static int proto_build_read_locked(android_binder_protocol_t* ctx,
                                   uint32_t thread_id,
                                   uint64_t read_buffer,
                                   uint64_t read_size,
                                   uint32_t* out_bytes,
                                   proto_read_plan_t* plan) {
    uint8_t* out = ctx->read_buf;
    uint32_t bytes = 0U;
    uint32_t txn_size = proto_txn_size(ctx->abi);

    plan->completions_used = 0U;
    plan->dead_used = 0U;
    plan->failed_used = 0U;
    plan->replies_used = 0U;
    plan->core_tx_used = 0U;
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
        uint32_t required = 4U + txn_size + proto_align4(payload_size);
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
        if (payload_addr < read_buffer) {
            return ANDROID_BINDER_PROTO_ERR_OVERFLOW;
        }
        proto_wr32(out + bytes, proto_br_reply(ctx->abi));
        proto_encode_txn(ctx->abi, out + bytes + 4U, 0U, entry->txn.code,
                         entry->txn.flags, entry->txn.sender_pid,
                         entry->txn.sender_euid, payload_size, payload_addr);
        if (payload_size > 0U) {
            for (uint32_t i = 0; i < payload_size; i++) {
                out[payload_off + i] = entry->payload[i];
            }
        }
        for (uint32_t i = payload_size; i < proto_align4(payload_size); i++) {
            out[payload_off + i] = 0U;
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
            uint32_t required = 4U + txn_size + proto_align4(payload_size);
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
            if (payload_addr < read_buffer) {
                return ANDROID_BINDER_PROTO_ERR_OVERFLOW;
            }
            proto_wr32(out + bytes, proto_br_transaction(ctx->abi));
            proto_encode_txn(ctx->abi, out + bytes + 4U, 0U, txn.code,
                             txn.flags, (uint32_t)txn.sender_pid,
                             txn.sender_euid, payload_size, payload_addr);
            if (payload_size > 0U) {
                for (uint32_t i = 0; i < payload_size; i++) {
                    out[payload_off + i] = payload[i];
                }
            }
            for (uint32_t i = payload_size; i < proto_align4(payload_size); i++) {
                out[payload_off + i] = 0U;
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
    plan.completions_used = 0U;
    plan.dead_used = 0U;
    plan.failed_used = 0U;
    plan.replies_used = 0U;
    plan.core_tx_used = 0U;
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

    /* Cancel pending calls sent by this context. */
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_PENDING_CALLS; i++) {
        proto_pending_call_t* p = &g_pending_calls[i];
        if (p->in_use && p->client_context_id == context_id) {
            proto_remove_frame_by_token_everywhere_locked(p->token);
            p->in_use = 0;
            p->delivered = 0;
            proto_diag_inc(&ctx->diag.pending_calls_cancelled);
        }
    }

    /* Cancel pending calls targeting this server and fail their clients. */
    if (ctx->has_service) {
        uint32_t service_id = ctx->self_handle.service_id;
        for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_PENDING_CALLS; i++) {
            proto_pending_call_t* p = &g_pending_calls[i];
            if (p->in_use && p->service_id == service_id) {
                proto_fail_pending_token_locked(p->token, 1, context_id, ctx);
            }
        }
        ctx->reply_stack_count = 0U;
        if (service_id != 0U) {
            (void)android_binder_node_destroy(service_id);
            proto_service_domains_remove_service_locked(service_id);
            for (size_t d = 0; d < ANDROID_BINDER_DOMAIN_MAX; d++) {
                if (g_context_managers[d].in_use &&
                    g_context_managers[d].handle.service_id == service_id) {
                    android_binder_protocol_t* owner =
                        proto_ctx_lookup_locked(
                            g_context_managers[d].owner_context_id);
                    if (owner) {
                        owner->is_context_manager = 0;
                    }
                    g_context_managers[d].in_use = 0;
                    g_context_managers[d].owner_context_id = 0U;
                }
            }
        }
    }

    /* Cancel queued core transactions sent by this client. */
    uint32_t core_cancelled = 0U;
    (void)android_binder_cancel_transactions_by_sender(
        ctx->caller_pid, ctx->caller_sid, &core_cancelled);

    proto_clear_context_manager_for_owner_locked(context_id);
    proto_service_domains_remove_owner_locked(context_id);

    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_HANDLES; i++) {
        ctx->handles[i].in_use = 0;
    }
    for (size_t i = 0; i < ANDROID_BINDER_PROTO_MAX_PENDING_REPLIES; i++) {
        ctx->replies[i].txn.payload_ptr = NULL;
        ctx->replies[i].txn.payload_size = 0U;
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
    }
    ctx->is_context_manager = 0;
    ctx->has_service = 0;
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

    free_slot->in_use = 1;
    free_slot->wire_handle = wire_handle;
    free_slot->core_handle = *core_handle;
    free_slot->domain = ctx->domain;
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
    ctx->has_service = 1;
    ctx->self_handle = *service_handle;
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
                      sizeof(g_next_call_token) +
                      sizeof(g_proto_lock));
}
