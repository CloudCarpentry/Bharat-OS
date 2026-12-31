#include "cap_internal.h"
#include "hal/hal_irq.h"
#include "ipc/mk_proto.h"
#include "sched/sched.h"
#include "time/ktime.h"

#include <limits.h>

/*
 * Capabilities shared between CPUs. A CSpace is changed only by the CPU that owns
 * it, so sharing and revoking are requests to that CPU over the message fabric.
 *
 * A revoke first asks every CPU that may hold a descendant to stop using it, and
 * frees entries only after all of them have answered. Requests to one CPU arrive in
 * the order they were sent, all in the control lane. The CPU waiting for a reply
 * keeps serving requests, so two CPUs may revoke at the same time. Handlers never
 * wait. Every request may be repeated.
 *
 * A capability in a message to another CPU is fetched by the receiver. The answer to
 * FETCH is installed as it arrives, so a MARK sent after it finds the new entry.
 *
 * The owner may also offer a capability with the message, so that the receiver need not
 * fetch it. An offer can wait for any time, and a MARK that is served meanwhile finds no
 * entry. So each CPU counts the shared entries that it ends, before it or anyone else sends
 * MARK for them. The receiver installs an offer only if that count has not changed. If it
 * changes later, MARK is still to come and finds the entry.
 *
 * A timeout says nothing about the request, which may still be served later. An INSTALL
 * that timed out was reported as failed, so its entry must not stay: the sender keeps a
 * note of it and repeats DISCARD until that is confirmed. DISCARD is queued behind the
 * INSTALL, so it also covers one that has not been served yet.
 */
#define CAP_REMOTE_CLASS 0x0043U
#define CAP_REMOTE_REPLY_NS (50 * BH_KTIME_NS_PER_MS)
#define CAP_REMOTE_FETCH_TRIES 4U
#define CAP_REMOTE_PIN_DRAIN_NS (5 * BH_KTIME_NS_PER_MS)
#define CAP_REMOTE_DRAIN_BUDGET 8U
#define CAP_REMOTE_CURSOR_END UINT32_MAX
#define CAP_REMOTE_FREE_IF_UNSHARED 0U /* K_ERR_AGAIN if something was shared onwards */
#define CAP_REMOTE_FREE_ALWAYS 1U      /* the children on other CPUs are gone */
#define CAP_REMOTE_UNCONFIRMED_MAX 8U

typedef enum {
    CAP_REMOTE_OP_INSTALL = 1, /* node is the parent of the new entry */
    CAP_REMOTE_OP_MARK = 2,    /* stop using what is derived from node; list onward shares */
    CAP_REMOTE_OP_FREE = 3,    /* free what is derived from node; cursor is a CAP_REMOTE_FREE_* */
    CAP_REMOTE_OP_DISCARD = 4, /* free what INSTALL made with this request and node */
    CAP_REMOTE_OP_REPLY = 5,
    CAP_REMOTE_OP_FETCH = 6,   /* node is an entry the sender wants a child of */
    CAP_REMOTE_OP_FETCHED = 7, /* answers FETCH: like INSTALL, but without a reply */
    CAP_REMOTE_OP_FETCH_COPY = 8, /* FETCH of a working copy, see cap_copies.c */
} cap_remote_op_t;

typedef struct {
    uint32_t request;
    uint32_t cursor;
    bh_cap_locator_t node;
    uint64_t rights;
    uint64_t object_ref;
    uint64_t object_id;
    uint32_t dst_cspace_id;
    uint32_t type;
    uint32_t flags;
    uint32_t scope_id;
    uint32_t object_core;
    uint32_t origin_core;
    uint32_t remote_depth;
    uint32_t reserved;
} cap_remote_request_t;

typedef struct {
    uint32_t request;
    int32_t status;
    uint32_t op;
    uint32_t cursor;       /* MARK: where to continue, or CAP_REMOTE_CURSOR_END */
    bh_cap_locator_t node; /* INSTALL: the new entry. MARK: an entry shared onwards */
    uint32_t node_cores;   /* MARK: CPUs that may hold children of node; 0 if none */
    uint32_t reserved;
} cap_remote_reply_t;

_Static_assert(sizeof(cap_remote_request_t) == 80U, "capability request wire size");
_Static_assert(offsetof(cap_remote_request_t, node) == 8U, "capability request node offset");
_Static_assert(offsetof(cap_remote_request_t, rights) == 24U, "capability request rights offset");
_Static_assert(offsetof(cap_remote_request_t, dst_cspace_id) == 48U, "capability request cspace offset");
_Static_assert(sizeof(cap_remote_reply_t) == 40U, "capability reply wire size");
_Static_assert(offsetof(cap_remote_reply_t, node) == 16U, "capability reply node offset");
_Static_assert(sizeof(cap_remote_request_t) <= BH_MK_INLINE_PAYLOAD_MAX, "capability request payload");
_Static_assert(MAX_CPUS <= 32U, "remote_child_cores has one bit per CPU");

typedef struct {
    bh_mk_endpoint_handle_t endpoint;
    uint32_t ready; /* released after endpoint is set */

    /* The one reply this CPU waits for. Used by this CPU only. */
    uint32_t last_request;
    uint32_t waiting_for; /* 0 when nobody waits */
    uint32_t waiting_core;
    bool answered;
    cap_remote_reply_t reply;

    /* Installs that timed out and may have happened */
    struct {
        bh_cap_locator_t parent;
        uint32_t request; /* 0 when unused */
        uint32_t core;
    } unconfirmed[CAP_REMOTE_UNCONFIRMED_MAX];
} cap_remote_cpu_t;

static cap_remote_cpu_t g_cap_remote[MAX_CPUS];

/* Written by its CPU only, and read by the CPUs that it made offers to. It stops at the
 * highest value, and then there are no more offers. */
static struct {
    unsigned long count;
} __attribute__((aligned(64))) g_cap_ended_shares[MAX_CPUS];

bool cap_type_can_cross_cores(cap_type_t type) {
    /* For other types object_ref is an address of an object that one CPU owns. That is
     * so for a process as well, but its operations run on its owner. An executable image never
     * changes, so every CPU may read it. */
    return type == CAP_TYPE_MEMORY || type == CAP_TYPE_ENDPOINT || type == CAP_TYPE_PROCESS ||
           type == CAP_TYPE_EXECUTABLE;
}

bool cap_remote_cpu_ready(uint32_t core) {
    return core < MAX_CPUS && __atomic_load_n(&g_cap_remote[core].ready, __ATOMIC_ACQUIRE) != 0U;
}

static kstatus_t cap_remote_send(uint32_t core, cap_remote_op_t op, const void *payload,
                                 uint32_t size) {
    uint32_t self = hal_cpu_get_id();
    if (!cap_remote_cpu_ready(self) || !cap_remote_cpu_ready(core)) {
        return K_ERR_DEV_OFFLINE;
    }
    return bh_mk_send(g_cap_remote[self].endpoint, g_cap_remote[core].endpoint,
                      CAP_REMOTE_CLASS, (uint16_t)op, BH_MK_LANE_CONTROL, payload, size,
                      NULL);
}

static uint32_t cap_remote_new_request(cap_remote_cpu_t *cpu) {
    if (++cpu->last_request == 0U) {
        cpu->last_request = 1U;
    }
    return cpu->last_request;
}

/* --- Work on the CSpaces of this CPU --- */

uint32_t g_cap_arrivals[MAX_CPUS][BH_CAP_ARRIVAL_LISTS];

static uint32_t *cap_arrival_list(const bh_cap_locator_t *parent) {
    uint32_t hash = parent->cspace_id * 31U + parent->slot + parent->generation;
    return &g_cap_arrivals[hal_cpu_get_id()][hash % BH_CAP_ARRIVAL_LISTS];
}

static capability_table_t *cap_arrival_at(uint32_t link, uint32_t *slot) {
    uint32_t position = link - 1U;
    *slot = position % BH_CAP_MAX_SLOTS;
    return g_cap_cspace_registry[hal_cpu_get_id()][position / BH_CAP_MAX_SLOTS].table;
}

capability_entry_t *cap_entry_at(uint32_t link) {
    uint32_t slot;
    const capability_table_t *table = cap_arrival_at(link, &slot);
    return cap_table_entry(table, slot);
}

void cap_arrival_add(capability_table_t *table, uint32_t slot) {
    capability_entry_t *entry = cap_table_entry(table, slot);
    if (cap_locator_is_null(&entry->parent) || entry->parent.owner_core == table->owner_core) {
        return;
    }
    uint32_t *list = cap_arrival_list(&entry->parent);
    uint32_t link = cap_position(table, slot) + 1U;
    entry->list_prev = 0U;
    entry->arrival_next = *list;
    if (*list != 0U) {
        cap_entry_at(*list)->list_prev = link;
    }
    *list = link;
}

void cap_arrival_remove(capability_table_t *table, uint32_t slot) {
    capability_entry_t *entry = cap_table_entry(table, slot);
    if (cap_locator_is_null(&entry->parent) || entry->parent.owner_core == table->owner_core) {
        return;
    }
    if (entry->list_prev != 0U) {
        cap_entry_at(entry->list_prev)->arrival_next = entry->arrival_next;
    } else {
        *cap_arrival_list(&entry->parent) = entry->arrival_next;
    }
    if (entry->arrival_next != 0U) {
        cap_entry_at(entry->arrival_next)->list_prev = entry->list_prev;
    }
    entry->arrival_next = 0U;
    entry->list_prev = 0U;
}

/* Finds the next child of node that arrived on this CPU, and moves *link past it. */
static bool cap_next_arrival(const bh_cap_locator_t *node, uint32_t *link, bh_cap_locator_t *out) {
    while (*link != 0U) {
        uint32_t slot;
        const capability_table_t *table = cap_arrival_at(*link, &slot);
        const capability_entry_t *entry = cap_table_entry(table, slot);
        *link = entry->arrival_next;
        if (cap_locator_same(&entry->parent, node)) {
            *out = cap_locator_make(table, slot, entry->generation, 0U);
            return true;
        }
    }
    return false;
}

/* Finds the next entry that is node, or was derived from it without leaving this CPU, and
 * that has children on other CPUs. The order is that of the positions: between two calls
 * entries may go away, and none that stays may be skipped. */
static kstatus_t cap_next_share_here(const bh_cap_locator_t *node, uint32_t cursor,
                                     cap_remote_reply_t *reply) {
    uint32_t best = UINT32_MAX;
    bool complete = node->owner_core != hal_cpu_get_id() ||
                    cap_tree_find_share(node, cursor, &best, &reply->node, &reply->node_cores);
    uint32_t link = *cap_arrival_list(node);
    bh_cap_locator_t found;
    while (cap_next_arrival(node, &link, &found)) {
        complete &= cap_tree_find_share(&found, cursor, &best, &reply->node, &reply->node_cores);
    }
    reply->cursor = best == UINT32_MAX ? CAP_REMOTE_CURSOR_END : best + 1U;
    return complete ? K_OK : K_ERR_BAD_STATE;
}

static kstatus_t cap_mark_here(const bh_cap_locator_t *node, uint32_t cursor,
                               cap_remote_reply_t *reply) {
    if (cursor == 0U) {
        uint32_t link = *cap_arrival_list(node);
        bh_cap_locator_t found;
        while (cap_next_arrival(node, &link, &found)) {
            cap_tree_mark_revoking(&found);
        }
    }
    return cap_next_share_here(node, cursor, reply);
}

static kstatus_t cap_free_here(const bh_cap_locator_t *node, uint32_t mode) {
    if (mode == CAP_REMOTE_FREE_IF_UNSHARED) {
        cap_remote_reply_t share = {0};
        kstatus_t status = cap_next_share_here(node, 0U, &share);
        if (status != K_OK || share.cursor != CAP_REMOTE_CURSOR_END) {
            return status != K_OK ? status : K_ERR_AGAIN;
        }
    }
    kstatus_t status = K_OK;
    uint32_t link = *cap_arrival_list(node);
    bh_cap_locator_t found;
    while (cap_next_arrival(node, &link, &found)) {
        kstatus_t freed = cap_tree_free(&found);
        if (freed != K_OK) {
            status = freed;
        }
    }
    return status;
}

static kstatus_t cap_install_here(const cap_remote_request_t *request,
                                  bh_cap_locator_t *out_node) {
    uint32_t core = hal_cpu_get_id();
    bh_cap_locator_t cspace = {.cspace_id = request->dst_cspace_id,
                               .owner_core = (uint16_t)core};
    capability_table_t *table = cap_locator_resolve_table(&cspace);
    cap_type_t type = (cap_type_t)request->type;
    if (table == NULL) {
        return K_ERR_CAP_STALE;
    }
    if (request->node.owner_core == core || !cap_type_can_cross_cores(type) ||
        !cap_rights_valid(type, request->rights) ||
        request->remote_depth > BH_CAP_MAX_REMOTE_DEPTH) {
        return K_ERR_INVALID_ARG;
    }

    cap_table_make_room(table);
    spin_lock(&table->lock);
    uint32_t slot;
    if (bh_id_allocator_alloc(&table->id_allocator, &slot) != K_OK) {
        spin_unlock(&table->lock);
        return K_ERR_NO_RESOURCES;
    }
    capability_entry_t *entry = cap_table_entry(table, slot);
    entry->id = slot + 1U;
    entry->state = CAP_STATE_LIVE;
    entry->type = type;
    entry->rights = request->rights;
    entry->flags = request->flags;
    entry->object_ref = request->object_ref;
    entry->parent = request->node;
    entry->first_child = cap_locator_null();
    entry->next_sibling = cap_locator_null();
    entry->generation = bh_cap_generation_next(entry->generation);
    entry->owner_core = request->object_core;
    entry->active_pins = 0U;
    entry->scope_id = request->scope_id;
    entry->instance_id.origin_core = request->origin_core;
    entry->instance_id.object_id = request->object_id;
    entry->instance_id.slot_gen = entry->generation;
    entry->instance_id.rights_digest = request->rights;
    entry->revocation_epoch = request->node.revocation_epoch;
    entry->remote_child_cores = 0U;
    entry->remote_depth = request->remote_depth;
    entry->install_request = request->request;
    entry->in_use = 1U;
    cap_arrival_add(table, slot);
    *out_node = cap_locator_make(table, slot, entry->generation,
                                 (uint32_t)entry->revocation_epoch);
    spin_unlock(&table->lock);

    cap_object_ref_acquire(type, request->object_ref, request->rights);
    return K_OK;
}

static uint32_t cap_id_of(const bh_cap_locator_t *node) {
    return (uint32_t)(node->slot + 1U) | (node->generation << BH_CAP_GEN_SHIFT);
}

static cap_remote_request_t cap_describe_child(const capability_entry_t *source,
                                               const bh_cap_locator_t *parent,
                                               uint32_t dst_cspace_id, cap_rights_mask_t rights) {
    return (cap_remote_request_t){
        .node = *parent,
        .rights = rights,
        .object_ref = source->object_ref,
        .object_id = source->instance_id.object_id,
        .dst_cspace_id = dst_cspace_id,
        .type = (uint32_t)source->type,
        .flags = source->flags,
        .scope_id = source->scope_id,
        .object_core = source->owner_core,
        .origin_core = source->instance_id.origin_core,
        .remote_depth = source->remote_depth + 1U,
    };
}

static kstatus_t cap_discard_here(const bh_cap_locator_t *parent, uint32_t request) {
    uint32_t link = *cap_arrival_list(parent);
    bh_cap_locator_t found;
    while (cap_next_arrival(parent, &link, &found)) {
        const capability_entry_t *entry = cap_locator_entry(&found);
        if (entry->install_request == request) {
            cap_tree_mark_revoking(&found);
            /* Handlers cannot ask other CPUs. Revoking the parent reaches those. */
            return entry->remote_child_cores != 0U ? K_ERR_BUSY : cap_tree_free(&found);
        }
    }
    return K_OK;
}

static void cap_serve(cap_remote_op_t op, const cap_remote_request_t *request,
                      cap_remote_reply_t *reply) {
    reply->request = request->request;
    reply->op = (uint32_t)op;
    reply->status = K_OK;
    if (op == CAP_REMOTE_OP_INSTALL) {
        reply->status = cap_install_here(request, &reply->node);
    } else if (op == CAP_REMOTE_OP_MARK) {
        reply->status = cap_mark_here(&request->node, request->cursor, reply);
    } else if (op == CAP_REMOTE_OP_DISCARD) {
        reply->status = cap_discard_here(&request->node, request->request);
    } else {
        reply->status = cap_free_here(&request->node, request->cursor);
    }
}

/* --- Messages --- */

static void cap_remote_take_reply(uint32_t src_core, const cap_remote_reply_t *reply) {
    cap_remote_cpu_t *cpu = &g_cap_remote[hal_cpu_get_id()];
    if (cpu->waiting_for != 0U && reply->request == cpu->waiting_for &&
        src_core == cpu->waiting_core) {
        cpu->reply = *reply;
        cpu->answered = true;
    } else if (reply->op == CAP_REMOTE_OP_DISCARD && reply->status == K_OK) {
        for (uint32_t i = 0; i < CAP_REMOTE_UNCONFIRMED_MAX; ++i) {
            if (cpu->unconfirmed[i].request == reply->request &&
                cpu->unconfirmed[i].core == src_core) {
                cpu->unconfirmed[i].request = 0U;
            }
        }
    }
}

/* The owner of the wanted entry answers with it, or with the reason why not. */
static kstatus_t cap_answer_fetch(uint32_t requester, bool working_copy,
                                  const cap_remote_request_t *request) {
    bh_cap_locator_t parent = cap_locator_null();
    capability_entry_t source;
    capability_table_t *table = cap_locator_resolve_table(&request->node);
    uint32_t cap_id = cap_id_of(&request->node);
    kstatus_t status = K_ERR_CAP_STALE;
    if (table != NULL) {
        status = working_copy ? cap_copy_to_core(table, cap_id, requester, &source, &parent)
                              : cap_share_with_core(table, cap_id, request->rights, requester,
                                                    &source, &parent);
    }
    /* A working copy is asked for by handle, which has only a part of the generation */
    if (status == K_OK && !working_copy && !cap_locator_same(&parent, &request->node)) {
        status = K_ERR_CAP_STALE;
    }
    if (status == K_OK) {
        cap_remote_request_t child =
            cap_describe_child(&source, &parent, request->dst_cspace_id,
                               working_copy ? source.rights : request->rights);
        child.request = request->request;
        return cap_remote_send(requester, CAP_REMOTE_OP_FETCHED, &child, sizeof(child));
    }
    cap_remote_reply_t reply = {
        .request = request->request, .op = CAP_REMOTE_OP_FETCH, .status = (int32_t)status};
    return cap_remote_send(requester, CAP_REMOTE_OP_REPLY, &reply, sizeof(reply));
}

/* Too late if this CPU stopped waiting: then nobody would own the entry. */
static void cap_take_fetched(uint32_t src_core, const cap_remote_request_t *child) {
    cap_remote_cpu_t *cpu = &g_cap_remote[hal_cpu_get_id()];
    if (cpu->waiting_for == 0U || child->request != cpu->waiting_for ||
        src_core != cpu->waiting_core) {
        return;
    }
    cpu->reply = (cap_remote_reply_t){.request = child->request, .op = CAP_REMOTE_OP_FETCHED};
    cap_remote_request_t unnamed = *child;
    unnamed.request = 0U; /* this CPU's number: the source must not take it for its own */
    cpu->reply.status = cap_install_here(&unnamed, &cpu->reply.node);
    cpu->answered = true;
}

static kstatus_t cap_remote_receive(bh_mk_endpoint_handle_t source,
                                    const bh_mk_wire_message_t *message, void *ctx) {
    (void)ctx;
    uint32_t src_core = message->header.src_core;
    if (message->header.message_class != CAP_REMOTE_CLASS || !cap_remote_cpu_ready(src_core) ||
        source != g_cap_remote[src_core].endpoint) {
        return K_ERR_DENIED;
    }

    if (message->header.opcode == CAP_REMOTE_OP_REPLY) {
        cap_remote_reply_t reply;
        if (message->header.payload_size != sizeof(reply)) {
            return K_ERR_INVALID_ARG;
        }
        memcpy(&reply, message->payload, sizeof(reply));
        cap_remote_take_reply(src_core, &reply);
        return K_OK;
    }

    cap_remote_request_t request;
    if (message->header.payload_size != sizeof(request)) {
        return K_ERR_INVALID_ARG;
    }
    memcpy(&request, message->payload, sizeof(request));

    cap_remote_op_t op = (cap_remote_op_t)message->header.opcode;
    if ((op == CAP_REMOTE_OP_INSTALL || op == CAP_REMOTE_OP_FETCHED ||
         op == CAP_REMOTE_OP_DISCARD) &&
        request.node.owner_core != src_core) {
        return K_ERR_DENIED; /* only the owner of a capability may share it */
    }
    if (op == CAP_REMOTE_OP_FETCH || op == CAP_REMOTE_OP_FETCH_COPY) {
        return cap_answer_fetch(src_core, op == CAP_REMOTE_OP_FETCH_COPY, &request);
    }
    if (op == CAP_REMOTE_OP_FETCHED) {
        cap_take_fetched(src_core, &request);
        return K_OK;
    }
    if (op != CAP_REMOTE_OP_INSTALL && op != CAP_REMOTE_OP_MARK && op != CAP_REMOTE_OP_FREE &&
        op != CAP_REMOTE_OP_DISCARD) {
        return K_ERR_UNSUPPORTED;
    }

    cap_remote_reply_t reply = {0};
    cap_serve(op, &request, &reply);
    kstatus_t sent = cap_remote_send(src_core, CAP_REMOTE_OP_REPLY, &reply, sizeof(reply));
    if (sent != K_OK && op == CAP_REMOTE_OP_INSTALL && reply.status == K_OK) {
        (void)cap_discard_here(&request.node, request.request);
    }
    return sent;
}

kstatus_t cap_remote_cpu_online(void) {
    uint32_t core = hal_cpu_get_id();
    if (core >= MAX_CPUS) {
        return K_ERR_INVALID_ARG;
    }
    if (cap_remote_cpu_ready(core)) {
        return K_OK;
    }
    bh_mk_endpoint_config_t config = {.handler_fn = cap_remote_receive,
                                      .message_class = CAP_REMOTE_CLASS};
    kstatus_t status = bh_mk_endpoint_bind(&config, &g_cap_remote[core].endpoint);
    if (status == K_OK) {
        __atomic_store_n(&g_cap_remote[core].ready, 1U, __ATOMIC_RELEASE);
    }
    return status;
}

/* Sends one request and waits for its reply, serving other CPUs meanwhile. */
static kstatus_t cap_remote_call(uint32_t core, cap_remote_op_t op,
                                 cap_remote_request_t *request, cap_remote_reply_t *out) {
    extern void arch_cpu_relax(void);
    cap_remote_cpu_t *cpu = &g_cap_remote[hal_cpu_get_id()];

    memset(out, 0, sizeof(*out));
    if (core == hal_cpu_get_id()) {
        cap_serve(op, request, out);
        return (kstatus_t)out->status;
    }
    if (cpu->waiting_for != 0U) {
        return K_ERR_BUSY;
    }
    if (sched_cpu_is_silent(core)) {
        return K_ERR_TIMEOUT; /* do not make every caller wait for it in turn */
    }

    request->request = cap_remote_new_request(cpu);
    cpu->answered = false;
    cpu->waiting_core = core;
    cpu->waiting_for = request->request;
    kstatus_t status = cap_remote_send(core, op, request, sizeof(*request));

    bh_kdeadline_t deadline = bh_deadline_after_ns(CAP_REMOTE_REPLY_NS);
    while (status == K_OK && !cpu->answered) {
        /* The interrupt handler drains the same queue */
        hal_irq_state_t irq = hal_irq_save_disable();
        (void)bh_mk_drain_local(CAP_REMOTE_DRAIN_BUDGET);
        hal_irq_restore(irq);
        if (!cpu->answered) {
            if (bh_deadline_expired(deadline)) {
                status = K_ERR_TIMEOUT;
            }
            arch_cpu_relax();
        }
    }
    cpu->waiting_for = 0U;
    if (status != K_OK) {
        return status;
    }
    *out = cpu->reply;
    return (kstatus_t)out->status;
}

static void cap_remote_send_discard(const cap_remote_cpu_t *cpu, uint32_t note) {
    cap_remote_request_t discard = {.request = cpu->unconfirmed[note].request,
                                    .node = cpu->unconfirmed[note].parent};
    (void)cap_remote_send(cpu->unconfirmed[note].core, CAP_REMOTE_OP_DISCARD, &discard,
                          sizeof(discard));
}

kstatus_t cap_remote_install(const capability_entry_t *source, const bh_cap_locator_t *parent,
                             const capability_table_t *dst, cap_rights_mask_t rights,
                             uint32_t *out_cap_id) {
    cap_remote_cpu_t *cpu = &g_cap_remote[hal_cpu_get_id()];
    uint32_t note = 0U;
    while (note < CAP_REMOTE_UNCONFIRMED_MAX && cpu->unconfirmed[note].request != 0U) {
        ++note;
    }
    if (note == CAP_REMOTE_UNCONFIRMED_MAX) {
        return K_ERR_NO_RESOURCES;
    }

    cap_remote_request_t request = cap_describe_child(source, parent, dst->cspace_id, rights);
    cap_remote_reply_t reply;
    kstatus_t status = cap_remote_call(dst->owner_core, CAP_REMOTE_OP_INSTALL, &request, &reply);
    if (status == K_OK) {
        *out_cap_id = cap_id_of(&reply.node);
    } else if (status == K_ERR_TIMEOUT && request.request != 0U) {
        cpu->unconfirmed[note].parent = *parent;
        cpu->unconfirmed[note].request = request.request;
        cpu->unconfirmed[note].core = dst->owner_core;
        cap_remote_send_discard(cpu, note);
    }
    return status;
}

void cap_remote_retry(void) {
    const cap_remote_cpu_t *cpu = &g_cap_remote[hal_cpu_get_id()];
    for (uint32_t i = 0; i < CAP_REMOTE_UNCONFIRMED_MAX; ++i) {
        /* A silent CPU takes nothing off its queue, so repeating would only fill it */
        if (cpu->unconfirmed[i].request != 0U && !sched_cpu_is_silent(cpu->unconfirmed[i].core)) {
            cap_remote_send_discard(cpu, i);
        }
    }
}

kstatus_t cap_remote_fetch(const bh_cap_locator_t *source, const capability_table_t *dst,
                           cap_rights_mask_t rights, uint32_t *out_cap_id) {
    if (!cap_remote_cpu_ready(source->owner_core)) {
        return K_ERR_DEV_OFFLINE;
    }
    cap_remote_request_t request = {
        .node = *source,
        .rights = rights,
        .dst_cspace_id = dst->cspace_id,
    };
    cap_remote_reply_t reply;
    kstatus_t status = K_ERR_TIMEOUT;
    /* The message is lost if this fails, so give a CPU that is in long kernel work time */
    for (uint32_t i = 0; i < CAP_REMOTE_FETCH_TRIES && status == K_ERR_TIMEOUT; ++i) {
        status = cap_remote_call(source->owner_core, CAP_REMOTE_OP_FETCH, &request, &reply);
    }
    if (status == K_OK) {
        *out_cap_id = cap_id_of(&reply.node);
    }
    return status;
}

void cap_remote_end_offers(void) {
    unsigned long *count = &g_cap_ended_shares[hal_cpu_get_id()].count;
    if (*count != ULONG_MAX) {
        __atomic_store_n(count, *count + 1UL, __ATOMIC_RELEASE);
    }
}

void bh_cap_transfer_offer(const bh_cap_locator_t *locator, cap_rights_mask_t rights,
                           uint32_t for_core, bh_cap_offer_t *out) {
    const uint32_t core = hal_cpu_get_id();
    *out = (bh_cap_offer_t){0};
    if (locator->owner_core != core || for_core == core || !cap_remote_cpu_ready(for_core)) {
        return;
    }
    /* This CPU serves MARK in an interrupt, so nothing may come between the two */
    hal_irq_state_t irq = hal_irq_save_disable();
    const unsigned long ended = g_cap_ended_shares[core].count;
    capability_table_t *table = cap_locator_resolve_table(locator);
    capability_entry_t source;
    bh_cap_locator_t parent;
    if (ended != ULONG_MAX && table != NULL &&
        cap_share_with_core(table, cap_id_of(locator), rights, for_core, &source, &parent) ==
            K_OK && cap_locator_same(&parent, locator)) {
        *out = (bh_cap_offer_t){
            .object_ref = source.object_ref,
            .object_id = source.instance_id.object_id,
            .ended_shares = ended,
            .type = (uint32_t)source.type,
            .flags = source.flags,
            .scope_id = source.scope_id,
            .object_core = source.owner_core,
            .origin_core = source.instance_id.origin_core,
            .remote_depth = (uint16_t)(source.remote_depth + 1U),
            .for_core = (uint16_t)for_core,
            .valid = true};
    }
    hal_irq_restore(irq);
}

kstatus_t bh_cap_transfer_take(const bh_cap_locator_t *locator, const bh_cap_offer_t *offer,
                               capability_table_t *destination, cap_rights_mask_t rights,
                               uint32_t *out_cap_id) {
    const uint32_t core = hal_cpu_get_id();
    if (!offer->valid || offer->for_core != core || locator->owner_core >= MAX_CPUS) {
        return bh_cap_transfer_install(locator, destination, rights, out_cap_id);
    }
    const cap_remote_request_t child = {
        .node = *locator,
        .rights = rights,
        .object_ref = offer->object_ref,
        .object_id = offer->object_id,
        .dst_cspace_id = destination->cspace_id,
        .type = offer->type,
        .flags = offer->flags,
        .scope_id = offer->scope_id,
        .object_core = offer->object_core,
        .origin_core = offer->origin_core,
        .remote_depth = offer->remote_depth};
    bh_cap_locator_t node;
    kstatus_t status = K_ERR_CAP_STALE;
    /* No MARK may be served between the check and the new entry */
    hal_irq_state_t irq = hal_irq_save_disable();
    if (__atomic_load_n(&g_cap_ended_shares[locator->owner_core].count, __ATOMIC_ACQUIRE) ==
        offer->ended_shares) {
        status = cap_install_here(&child, &node);
    }
    hal_irq_restore(irq);
    if (status == K_OK) {
        *out_cap_id = cap_id_of(&node);
        return K_OK;
    }
    /* The owner says whether it is still there */
    return bh_cap_transfer_install(locator, destination, rights, out_cap_id);
}

kstatus_t cap_remote_fetch_copy(const bh_cap_locator_t *source, const capability_table_t *dst,
                                uint32_t *out_cap_id) {
    if (!cap_remote_cpu_ready(source->owner_core)) {
        return K_ERR_DEV_OFFLINE;
    }
    cap_remote_request_t request = {.node = *source, .dst_cspace_id = dst->cspace_id};
    cap_remote_reply_t reply;
    kstatus_t status =
        cap_remote_call(source->owner_core, CAP_REMOTE_OP_FETCH_COPY, &request, &reply);
    if (status == K_OK) {
        *out_cap_id = cap_id_of(&reply.node);
    }
    return status;
}

static kstatus_t cap_remote_free(uint32_t core, const bh_cap_locator_t *node, uint32_t mode) {
    bh_kdeadline_t deadline = bh_deadline_after_ns(CAP_REMOTE_PIN_DRAIN_NS);
    kstatus_t status;
    do {
        cap_remote_request_t request = {.node = *node, .cursor = mode};
        cap_remote_reply_t reply;
        status = cap_remote_call(core, CAP_REMOTE_OP_FREE, &request, &reply);
    } while (status == K_ERR_BUSY && !bh_deadline_expired(deadline));
    return status;
}

/* Follows every share from root across CPUs, depth first. The first walk only marks.
 * The second one frees the entries on the other CPUs, children before parents. If a CPU
 * does not answer, the others still have to stop using their copies. */
static kstatus_t cap_remote_walk(const bh_cap_locator_t *root, bool release) {
    struct {
        bh_cap_locator_t node;
        uint32_t cores;
        uint32_t cursor;
    } stack[BH_CAP_MAX_REMOTE_DEPTH + 1U];
    uint32_t depth = 1U;
    stack[0].node = *root;
    stack[0].cores = 1U << hal_cpu_get_id();
    stack[0].cursor = 0U;
    kstatus_t result = K_OK;

    while (depth != 0U) {
        uint32_t top = depth - 1U;
        if (stack[top].cores == 0U) {
            depth--;
            continue;
        }
        uint32_t core = (uint32_t)__builtin_ctz(stack[top].cores);
        if (release && top != 0U && stack[top].cursor == 0U) {
            /* The first walk marked everything, so nothing new can have been shared */
            kstatus_t status = cap_remote_free(core, &stack[top].node, CAP_REMOTE_FREE_IF_UNSHARED);
            if (status == K_OK) {
                stack[top].cores &= ~(1U << core);
                continue;
            }
            if (status != K_ERR_AGAIN) {
                return status;
            }
        }
        if (stack[top].cursor != CAP_REMOTE_CURSOR_END) {
            cap_remote_request_t request = {.node = stack[top].node,
                                            .cursor = stack[top].cursor};
            cap_remote_reply_t reply;
            kstatus_t status = cap_remote_call(core, CAP_REMOTE_OP_MARK, &request, &reply);
            if (status != K_OK) {
                if (release) {
                    return status;
                }
                result = status;
                stack[top].cores &= ~(1U << core);
                stack[top].cursor = 0U;
                continue;
            }
            stack[top].cursor = reply.cursor;
            if (reply.node_cores != 0U) {
                if (depth == BHARAT_ARRAY_SIZE(stack)) {
                    return K_ERR_BAD_STATE;
                }
                stack[depth].node = reply.node;
                stack[depth].cores = reply.node_cores;
                stack[depth].cursor = 0U;
                depth++;
            }
            continue;
        }
        if (release && top != 0U) {
            kstatus_t status = cap_remote_free(core, &stack[top].node, CAP_REMOTE_FREE_ALWAYS);
            if (status != K_OK) {
                return status;
            }
        }
        stack[top].cores &= ~(1U << core);
        stack[top].cursor = 0U;
    }
    return result;
}

kstatus_t cap_remote_revoke(const bh_cap_locator_t *root) {
    kstatus_t status = cap_remote_walk(root, false);
    return (status == K_OK) ? cap_remote_walk(root, true) : status;
}
