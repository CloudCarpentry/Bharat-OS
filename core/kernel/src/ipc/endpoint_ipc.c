#include "ipc_endpoint.h"
#include "sched/sched.h"
#include "kernel_safety.h"
#include "cap_policy.h"
#include "mm/mem_account.h"
#include "spinlock.h"
#include "bharat/cpu_limits.h"
#include "hal/hal.h"
#include "lib/base/string.h"

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

typedef struct {
    uint8_t in_use;
    ipc_endpoint_state_t state;
    uint32_t generation;
    uint32_t owner_core;

    /* Explicit reference & claim tracking (Amendment B & C) */
    uint32_t send_cap_refs;
    uint32_t recv_cap_refs;
    uint32_t active_claims;

    // Counters
    uint32_t queued_msgs;
    uint32_t dropped_msgs;
    uint32_t timeouts;

    ipc_message_t msg;
    uint8_t has_msg;
    bool notified; /* the next receive returns IPC_ERR_NOTIFIED */
    /* Pointer-free pending transfer; has_msg is 0 empty, 1 queued, 2 claimed.
     * Endpoint lock protects message/claim state. CSpace installation runs only
     * after releasing it; no endpoint lock spans a capability operation. */
    bh_cap_locator_t cap_transfer_source;
    bh_cap_offer_t cap_offer;

    /* Second transfer slot for explicit RPC reply send capability (Amendment D) */
    uint32_t reply_cap_transfer_id;
    uint64_t reply_cap_transfer_rights;
    bh_cap_locator_t reply_cap_transfer_source;
    bh_cap_offer_t reply_cap_offer;

    /* The CPU that last received here, plus one. It is only a guess at the next one, so it
     * is read without the lock. */
    uint32_t receiver_core;

    ipc_provenance_t provenance;
    mem_account_t *account; /* of the program that created it */
    spinlock_t lock;
    wait_queue_t senders;
    wait_queue_t receivers;
#if defined(BHARAT_IPC_URGENT_REQUESTS)
    uint64_t place_for; /* the sender that was woken to put its message here, or 0 */
    uint32_t place_priority;
#endif
#if SCHED_HAS_LOANS
    /* The message is a request of a caller that waits at this endpoint, or 0, and the number of that wait */
    uint64_t msg_call;
    uint32_t msg_call_number;
    /* Here a caller waits for the answer to its request. Each wait and each loan gets a new number. */
    uint32_t last_number;
    uint32_t call; /* the number of the wait, or 0 */
    uint32_t loan; /* the number of the loan that counts, or 0. Any CPU may read it without the lock. */
    uint64_t loan_to; /* the thread that has it */
    uint64_t call_program;
    uint32_t call_priority;
#endif
} ipc_endpoint_t;

/* Per-core partitioned endpoint pool. Lifecycle state changes are owned by owner_core. */
static ipc_endpoint_t g_endpoints[MAX_CPUS][BHARAT_IPC_ENDPOINTS_PER_CORE];

static inline uint64_t endpoint_make_ref(uint32_t owner_core, uint32_t slot, uint32_t generation) {
    return ((uint64_t)(owner_core & 0xFFFFU) << 48) |
           ((uint64_t)generation << 16) |
           (uint64_t)(slot & 0xFFFFU);
}

static inline void endpoint_unpack_ref(uint64_t ref, uint32_t *out_core, uint32_t *out_slot, uint32_t *out_gen) {
    if (out_core) *out_core = (uint32_t)((ref >> 48) & 0xFFFFU);
    if (out_gen)  *out_gen  = (uint32_t)((ref >> 16) & 0xFFFFFFFFU);
    if (out_slot) *out_slot = (uint32_t)(ref & 0xFFFFU);
}

static uint64_t ipc_wait_deadline(uint64_t timeout_ticks) {
    if (timeout_ticks == 0U || timeout_ticks == UINT64_MAX) return 0U;
    uint64_t now = sched_get_ticks();
    return timeout_ticks > UINT64_MAX - now ? UINT64_MAX : now + timeout_ticks;
}

/* Every CPU counts its own ticks, and a wait may go on on another CPU. */
static uint64_t ipc_ticks_until(uint64_t deadline) {
    uint64_t now = sched_get_ticks();
    return deadline > now ? deadline - now : 0U;
}

static bool ipc_message_has_caps(const ipc_endpoint_t *ep) {
    return ep->msg.cap_transfer_id != 0U || ep->reply_cap_transfer_id != 0U;
}

static ipc_endpoint_t* endpoint_by_ref(uint64_t ref) {
    uint32_t core = 0U, slot = 0U, gen = 0U;
    endpoint_unpack_ref(ref, &core, &slot, &gen);

    if (core >= MAX_CPUS || slot >= BHARAT_IPC_ENDPOINTS_PER_CORE) {
        return NULL;
    }
    ipc_endpoint_t *ep = &g_endpoints[core][slot];
    if (ep->in_use == 0U) {
        return NULL;
    }
    if (ep->generation != gen) {
        return NULL; // Stale endpoint
    }
    return ep;
}

/* Call with ep->lock held: the slot may have been reused since the reference was read. */
static bool endpoint_is(const ipc_endpoint_t *ep, uint64_t ref) {
    uint32_t gen = 0U;
    endpoint_unpack_ref(ref, NULL, NULL, &gen);
    return ep->in_use != 0U && ep->generation == gen;
}

/* Returns the endpoint with its lock held, or NULL. */
static ipc_endpoint_t *endpoint_lock_ref(uint64_t ref) {
    ipc_endpoint_t *ep = endpoint_by_ref(ref);
    if (!ep) return NULL;
    spin_lock(&ep->lock);
    if (!endpoint_is(ep, ref)) {
        spin_unlock(&ep->lock);
        return NULL;
    }
    return ep;
}

/* Call with the endpoint's lock held, then unlock and call sched_block(). The thread
 * counts as blocked from here on: a sender on another CPU may take it off the queue
 * before sched_block() runs, and its wakeup waits until then. */
static void ipc_wait_queue_add(wait_queue_t *queue, bh_thread_t *thread) {
    thread->state = THREAD_STATE_BLOCKED;
    sched_wait_queue_enqueue(queue, thread);
}

static bool ipc_wait_queue_remove(wait_queue_t *queue, bh_thread_t *target) {
    if (!queue || !target || !queue->head) {
        return false;
    }
    bh_thread_t *prev = NULL;
    bh_thread_t *curr = queue->head;
    while (curr != NULL) {
        if (curr == target) {
            if (prev != NULL) {
                prev->next_waiter = curr->next_waiter;
            } else {
                queue->head = curr->next_waiter;
            }
            if (queue->tail == curr) {
                queue->tail = prev;
            }
            curr->next_waiter = NULL;
            return true;
        }
        prev = curr;
        curr = curr->next_waiter;
    }
    return false;
}

/*
 * Who puts the next message into the endpoint, with its lock held. By default the first that waited is
 * woken, and any sender that comes before it takes the place.
 *
 * With BHARAT_IPC_URGENT_REQUESTS senders wait in the order of their priority, and by arrival among
 * equals. The place is kept for the one that is woken, because others could otherwise take it again and
 * again. Only a more urgent sender still takes it: the one that is woken may have to wait for its CPU.
 */
#if defined(BHARAT_IPC_URGENT_REQUESTS)
static bool ipc_may_put(ipc_endpoint_t *ep) {
    const bh_thread_t *self = sched_current_thread();
    if (ep->has_msg != 0U) return false;
    return ep->place_for == 0U ||
           (self && (self->thread_id == ep->place_for || self->priority > ep->place_priority));
}

static void ipc_put_done(ipc_endpoint_t *ep) {
    bh_thread_t *self = sched_current_thread();
    ep->place_for = 0U;
    if (self) self->ipc_place = 0U;
}

static void ipc_add_sender(ipc_endpoint_t *ep, bh_thread_t *thread) {
    /* One that lost the place was there before its equals */
    const bool was_next = thread->ipc_place != 0U;
    bh_thread_t *before = NULL;
    bh_thread_t *next = ep->senders.head;
    while (next && (next->priority > thread->priority ||
                    (next->priority == thread->priority && !was_next))) {
        before = next;
        next = next->next_waiter;
    }
    thread->ipc_place = 0U;
    thread->state = THREAD_STATE_BLOCKED;
    thread->next_waiter = next;
    if (before) before->next_waiter = thread;
    else ep->senders.head = thread;
    if (!next) ep->senders.tail = thread;
}

static bh_thread_t *ipc_next_sender(ipc_endpoint_t *ep) {
    bh_thread_t *sender = sched_wait_queue_dequeue(&ep->senders);
    ep->place_for = sender ? sender->thread_id : 0U;
    if (sender) {
        ep->place_priority = sender->priority;
        sender->ipc_place = endpoint_make_ref(
            ep->owner_core, (uint32_t)(ep - g_endpoints[ep->owner_core]), ep->generation);
    }
    return sender;
}
#else
static bool ipc_may_put(const ipc_endpoint_t *ep) { return ep->has_msg == 0U; }
static void ipc_put_done(ipc_endpoint_t *ep) { (void)ep; }
static void ipc_add_sender(ipc_endpoint_t *ep, bh_thread_t *thread) { ipc_wait_queue_add(&ep->senders, thread); }
static bh_thread_t *ipc_next_sender(ipc_endpoint_t *ep) { return sched_wait_queue_dequeue(&ep->senders); }
#endif

/*
 * Loans, see ADR-062. A caller waits at an endpoint of its own, and that endpoint knows who has the loan.
 * It counts until one of these happens: the caller gets a message there, whatever it is, or stops waiting.
 * Or the thread that has it gives up the right to answer, receives again where the request came from,
 * or takes another request. Only one thread has it, the last one that got the request.
 */
#if SCHED_HAS_LOANS
static uint32_t ipc_new_number(ipc_endpoint_t *ep) {
    if (++ep->last_number == 0U) ep->last_number = 1U;
    return ep->last_number;
}

/* With the lock of the endpoint. Returns the thread that had a loan, or 0. */
static uint64_t ipc_end_loan_locked(ipc_endpoint_t *ep) {
    const uint64_t thread = ep->loan != 0U ? ep->loan_to : 0U;
    __atomic_store_n(&ep->loan, 0U, __ATOMIC_RELEASE);
    return thread;
}

static void ipc_tell_loan_is_over(uint64_t tid) {
    const bh_thread_t *self = sched_current_thread();
    if (tid == 0U) return;
    if (self && self->thread_id == tid) sched_loan_begin(NULL);
    else sched_loan_over(tid);
}

bool ipc_endpoint_loan_counts(uint64_t endpoint_obj_ref, uint32_t number) {
    uint32_t core = 0U, slot = 0U;
    endpoint_unpack_ref(endpoint_obj_ref, &core, &slot, NULL);
    /* Numbers go on when the slot is used again, so this one is not mistaken for another */
    return core < MAX_CPUS && slot < BHARAT_IPC_ENDPOINTS_PER_CORE &&
           __atomic_load_n(&g_endpoints[core][slot].loan, __ATOMIC_ACQUIRE) == number;
}

static int ipc_lookup_endpoint(capability_table_t *table, uint32_t cap, cap_rights_mask_t right,
                               capability_entry_t *out);

void ipc_endpoint_call_begin(capability_table_t *table, uint32_t reply_cap, uint32_t recv_cap) {
    bh_thread_t *self = sched_current_thread();
    capability_entry_t answer, wait;
    if (reply_cap == 0U || !self || !self->process || !sched_has_budget(self->process) ||
        ipc_lookup_endpoint(table, reply_cap, CAP_RIGHT_ENDPOINT_SEND, &answer) != IPC_OK ||
        ipc_lookup_endpoint(table, recv_cap, CAP_RIGHT_ENDPOINT_RECEIVE, &wait) != IPC_OK ||
        answer.object_ref != wait.object_ref) return;
    ipc_endpoint_t *ep = endpoint_lock_ref(wait.object_ref);
    if (!ep) return;
    const uint64_t before = ipc_end_loan_locked(ep); /* another thread that waits here too */
    ep->call = ipc_new_number(ep);
    ep->call_program = self->process->process_id;
    /* What others lend it is not its own to lend */
    ep->call_priority = self->raised_by_loan ? self->base_priority : self->priority;
    self->ipc_call = wait.object_ref;
    self->ipc_call_number = ep->call;
    spin_unlock(&ep->lock);
    ipc_tell_loan_is_over(before);
}

void ipc_endpoint_call_end(bh_thread_t *thread) {
    if (!thread || thread->ipc_call == 0U) return;
    ipc_endpoint_t *ep = endpoint_lock_ref(thread->ipc_call);
    thread->ipc_call = 0U;
    if (!ep) return;
    uint64_t served_by = 0U;
    if (ep->call == thread->ipc_call_number) {
        ep->call = 0U;
        served_by = ipc_end_loan_locked(ep);
    }
    spin_unlock(&ep->lock);
    ipc_tell_loan_is_over(served_by);
}

/* The thread gets the loan of this wait, if the caller still waits. Returns false if not. */
static bool ipc_lend(uint64_t endpoint, uint32_t call, uint64_t tid, uint64_t from, sched_loan_t *out) {
    ipc_endpoint_t *ep = endpoint_lock_ref(endpoint);
    if (!ep) return false;
    if (ep->call != call) {
        spin_unlock(&ep->lock);
        return false;
    }
    const uint64_t before = ipc_end_loan_locked(ep);
    *out = (sched_loan_t){.endpoint = endpoint, .from = from, .program_id = ep->call_program,
                          .number = ipc_new_number(ep), .priority = ep->call_priority};
    ep->loan_to = tid;
    __atomic_store_n(&ep->loan, out->number, __ATOMIC_RELEASE);
    spin_unlock(&ep->lock);
    if (before != tid) ipc_tell_loan_is_over(before);
    return true;
}

/* A service sleeps with its own priority. It gets the loan before it wakes, so that it need not wait
 * for its CPU first. Call with no lock held. */
static void ipc_offer_loan(bh_thread_t *receiver, uint64_t from) {
    const bh_thread_t *self = sched_current_thread();
    sched_loan_t loan;
    if (!receiver || !self || self->ipc_call == 0U ||
        !ipc_lend(self->ipc_call, self->ipc_call_number, receiver->thread_id, from, &loan)) return;
    const uint32_t number = loan.number;
    loan.number = 0U;
    receiver->offered_loan = loan;
    __atomic_store_n(&receiver->offered_loan.number, number, __ATOMIC_RELEASE);
}

/* The running thread has the request. Call with no lock held. */
static void ipc_take_loan(uint64_t endpoint, uint32_t call, uint64_t from) {
    bh_thread_t *self = sched_current_thread();
    sched_loan_t loan = {0};
    if (!self || (endpoint == 0U && self->loan.number == 0U)) return; /* nobody lends anything */
    if (self->loan.number != 0U && self->loan.endpoint == endpoint && !self->loan.taken &&
        ipc_endpoint_loan_counts(endpoint, self->loan.number)) {
        self->loan.taken = true; /* it was woken for this one */
        return;
    }
    const bool lent = endpoint != 0U && ipc_lend(endpoint, call, self->thread_id, from, &loan);
    loan.taken = true;
    sched_loan_begin(lent ? &loan : NULL);
}

static void ipc_return_loan(const bh_thread_t *self) {
    ipc_endpoint_t *ep = endpoint_lock_ref(self->loan.endpoint);
    if (ep) {
        if (ep->loan == self->loan.number) (void)ipc_end_loan_locked(ep);
        spin_unlock(&ep->lock);
    }
    sched_loan_begin(NULL);
}

/* Who receives again at the endpoint of a service does not work for the last caller any more */
static void ipc_receive_begins(uint64_t from) {
    const bh_thread_t *self = sched_current_thread();
    if (self && self->loan.number != 0U && self->loan.from == from) ipc_return_loan(self);
}

/* It was woken for a request, and then did not get it */
static void ipc_receive_ends(void) {
    const bh_thread_t *self = sched_current_thread();
    if (self && self->loan.number != 0U && !self->loan.taken) ipc_return_loan(self);
}

static void ipc_stamp_request(ipc_endpoint_t *ep, bool may_answer) {
    const bh_thread_t *self = sched_current_thread();
    const bool lends = may_answer && self && self->ipc_call != 0U;
    ep->msg_call = lends ? self->ipc_call : 0U;
    ep->msg_call_number = lends ? self->ipc_call_number : 0U;
}
#endif

static void ipc_endpoint_clear_msg_locked(ipc_endpoint_t *ep) {
    ep->msg.msg_len = 0U;
    ep->msg.cap_transfer_id = 0U;
    ep->msg.cap_transfer_rights = 0U;
    ep->cap_transfer_source = (bh_cap_locator_t){0};
    ep->cap_offer = (bh_cap_offer_t){0};
    ep->reply_cap_transfer_id = 0U;
    ep->reply_cap_transfer_rights = 0U;
    ep->reply_cap_transfer_source = (bh_cap_locator_t){0};
    ep->reply_cap_offer = (bh_cap_offer_t){0};
    ep->provenance = (ipc_provenance_t){0};
    ep->has_msg = 0U;
#if defined(BHARAT_IPC_URGENT_REQUESTS)
    ep->place_for = 0U;
#endif
#if SCHED_HAS_LOANS
    ep->msg_call = 0U;
#endif
}

/* Call with ep->lock held. Any CPU can do this. */
static void ipc_endpoint_give_back_locked(ipc_endpoint_t *ep) {
    mem_account_give_object(ep->account, MEM_ACCOUNT_ENDPOINTS);
    mem_account_put(ep->account);
    ep->account = NULL;
    ep->in_use = 0U;
}

/* Must be called with ep->lock held. Reclaims the slot only after all capability
 * references, in-flight claims, and wait queues are settled. */
static void ipc_endpoint_try_reclaim_locked(ipc_endpoint_t *ep) {
    if (!ep || ep->in_use == 0U) {
        return;
    }
    if (ep->state != IPC_ENDPOINT_STATE_CLOSED &&
        ep->state != IPC_ENDPOINT_STATE_CLOSING &&
        ep->state != IPC_ENDPOINT_STATE_REVOKED) {
        return;
    }
    if (ep->send_cap_refs == 0U &&
        ep->recv_cap_refs == 0U &&
        ep->active_claims == 0U &&
        ep->senders.head == NULL &&
        ep->receivers.head == NULL) {
        ipc_endpoint_clear_msg_locked(ep);
#if SCHED_HAS_LOANS
        ep->call = 0U;
        (void)ipc_end_loan_locked(ep); /* whoever had it finds out */
#endif
        ep->state = IPC_ENDPOINT_STATE_FREE;
        ep->generation++;
        if (ep->generation == 0U) {
            ep->generation = 1U;
        }
        ipc_endpoint_give_back_locked(ep);
    }
}

int ipc_endpoint_acquire_send_cap(uint64_t endpoint_obj_ref) {
    ipc_endpoint_t *ep = endpoint_lock_ref(endpoint_obj_ref);
    if (!ep) return IPC_ERR_INVALID;
    if (ep->in_use == 0U || ep->state != IPC_ENDPOINT_STATE_READY) {
        spin_unlock(&ep->lock);
        return IPC_ERR_CLOSED;
    }
    ep->send_cap_refs++;
    spin_unlock(&ep->lock);
    return IPC_OK;
}

int ipc_endpoint_acquire_recv_cap(uint64_t endpoint_obj_ref) {
    ipc_endpoint_t *ep = endpoint_lock_ref(endpoint_obj_ref);
    if (!ep) return IPC_ERR_INVALID;
    if (ep->in_use == 0U || ep->state != IPC_ENDPOINT_STATE_READY) {
        spin_unlock(&ep->lock);
        return IPC_ERR_CLOSED;
    }
    ep->recv_cap_refs++;
    spin_unlock(&ep->lock);
    return IPC_OK;
}

kstatus_t ipc_endpoint_probe(uint64_t endpoint_obj_ref) {
    ipc_endpoint_t *ep = endpoint_lock_ref(endpoint_obj_ref);
    if (!ep) return K_ERR_NOT_FOUND;
    bool open = ep->in_use != 0U && ep->state == IPC_ENDPOINT_STATE_READY &&
                ep->recv_cap_refs != 0U;
    spin_unlock(&ep->lock);
    return open ? K_OK : K_ERR_NOT_FOUND;
}

void ipc_endpoint_notify(uint64_t endpoint_obj_ref) {
    ipc_endpoint_t *ep = endpoint_lock_ref(endpoint_obj_ref);
    if (!ep) return;
    bh_thread_t *receiver = NULL;
    if (ep->state == IPC_ENDPOINT_STATE_READY) {
        ep->notified = true;
        receiver = sched_wait_queue_dequeue(&ep->receivers);
    }
    spin_unlock(&ep->lock);
    if (receiver) {
        receiver->ipc_wakeup_reason = IPC_OK; /* it looks at the endpoint again */
        receiver->ipc_deadline_ticks = 0U;
        sched_wakeup(receiver);
    }
}

int ipc_endpoint_release_send_cap(uint64_t endpoint_obj_ref) {
    ipc_endpoint_t *ep = endpoint_lock_ref(endpoint_obj_ref);
    if (!ep) return IPC_ERR_INVALID;
    if (ep->send_cap_refs > 0U) {
        ep->send_cap_refs--;
    }
    if (ep->send_cap_refs == 0U && ep->recv_cap_refs == 0U &&
        ep->state == IPC_ENDPOINT_STATE_READY) {
        ep->state = IPC_ENDPOINT_STATE_CLOSED;
    }
#if SCHED_HAS_LOANS
    /* Was this the right to answer? */
    const bh_thread_t *self = sched_current_thread();
    const uint64_t served_by =
        self && self->thread_id == ep->loan_to ? ipc_end_loan_locked(ep) : 0U;
#endif
    ipc_endpoint_try_reclaim_locked(ep);
    spin_unlock(&ep->lock);
#if SCHED_HAS_LOANS
    ipc_tell_loan_is_over(served_by);
#endif
    return IPC_OK;
}

int ipc_endpoint_release_recv_cap(uint64_t endpoint_obj_ref) {
    ipc_endpoint_t *ep = endpoint_lock_ref(endpoint_obj_ref);
    if (!ep) return IPC_ERR_INVALID;

    bh_thread_t *wake_list = NULL;
    if (ep->recv_cap_refs > 0U) {
        ep->recv_cap_refs--;
    }
    /* Only transition to CLOSED if NO receive capabilities remain */
    if (ep->recv_cap_refs == 0U && ep->state == IPC_ENDPOINT_STATE_READY) {
        ep->state = IPC_ENDPOINT_STATE_CLOSED;
        if (ep->has_msg == 1U) {
            ipc_endpoint_clear_msg_locked(ep);
        }
        bh_thread_t *s = NULL;
        while ((s = sched_wait_queue_dequeue(&ep->senders)) != NULL) {
            s->ipc_wakeup_reason = IPC_ERR_CLOSED;
            s->ipc_deadline_ticks = 0U;
            s->next_waiter = wake_list;
            wake_list = s;
        }
        bh_thread_t *r = NULL;
        while ((r = sched_wait_queue_dequeue(&ep->receivers)) != NULL) {
            r->ipc_wakeup_reason = IPC_ERR_CLOSED;
            r->ipc_deadline_ticks = 0U;
            r->next_waiter = wake_list;
            wake_list = r;
        }
    }
    ipc_endpoint_try_reclaim_locked(ep);
    spin_unlock(&ep->lock);

    while (wake_list != NULL) {
        bh_thread_t *next = wake_list->next_waiter;
        wake_list->next_waiter = NULL;
        sched_wakeup(wake_list);
        wake_list = next;
    }
    return IPC_OK;
}

int ipc_endpoint_owner_close(capability_table_t *table, uint32_t cap_id) {
    if (!table || cap_id == 0U) {
        return IPC_ERR_INVALID;
    }
    capability_entry_t e;
    if (cap_table_lookup(table, cap_id, CAP_TYPE_ENDPOINT, CAP_RIGHT_ENDPOINT_RECEIVE, &e) != 0) {
        return IPC_ERR_PERM;
    }
    ipc_endpoint_t *ep = endpoint_by_ref(e.object_ref);
    if (!ep) {
        return IPC_ERR_INVALID;
    }
    if (ep->owner_core != hal_cpu_get_id()) {
        return IPC_ERR_PERM;
    }

    bh_thread_t *wake_list = NULL;
    spin_lock(&ep->lock);
    if (ep->state == IPC_ENDPOINT_STATE_READY || ep->state == IPC_ENDPOINT_STATE_CLOSING) {
        ep->state = IPC_ENDPOINT_STATE_CLOSING;
        if (ep->has_msg == 1U) {
            ipc_endpoint_clear_msg_locked(ep);
        }
        bh_thread_t *s = NULL;
        while ((s = sched_wait_queue_dequeue(&ep->senders)) != NULL) {
            s->ipc_wakeup_reason = IPC_ERR_CLOSED;
            s->ipc_deadline_ticks = 0U;
            s->next_waiter = wake_list;
            wake_list = s;
        }
        bh_thread_t *r = NULL;
        while ((r = sched_wait_queue_dequeue(&ep->receivers)) != NULL) {
            r->ipc_wakeup_reason = IPC_ERR_CLOSED;
            r->ipc_deadline_ticks = 0U;
            r->next_waiter = wake_list;
            wake_list = r;
        }
        ep->state = IPC_ENDPOINT_STATE_CLOSED;
    }
    ipc_endpoint_try_reclaim_locked(ep);
    spin_unlock(&ep->lock);

    while (wake_list != NULL) {
        bh_thread_t *next = wake_list->next_waiter;
        wake_list->next_waiter = NULL;
        sched_wakeup(wake_list);
        wake_list = next;
    }
    return IPC_OK;
}

int ipc_endpoint_cancel_waiter(uint64_t endpoint_obj_ref, bh_thread_t *thread, int cancel_reason) {
    if (!thread) return IPC_ERR_INVALID;
    ipc_endpoint_t *ep = endpoint_lock_ref(endpoint_obj_ref);
    if (!ep) return IPC_ERR_INVALID;

    bool unlinked = false;
    if (ipc_wait_queue_remove(&ep->senders, thread) ||
        ipc_wait_queue_remove(&ep->receivers, thread)) {
        if (ep->queued_msgs > 0U) {
            ep->queued_msgs--;
        }
        thread->ipc_wakeup_reason = (cancel_reason != 0) ? cancel_reason : IPC_ERR_CANCELLED;
        thread->ipc_deadline_ticks = 0U;
        unlinked = true;
    }
    ipc_endpoint_try_reclaim_locked(ep);
    spin_unlock(&ep->lock);

    if (unlinked) {
        sched_wakeup(thread);
        return IPC_OK;
    }
    return IPC_ERR_INVALID;
}

void ipc_endpoint_cancel_all_for_thread(bh_thread_t *thread, int cancel_reason) {
    if (!thread) return;
    for (uint32_t c = 0U; c < MAX_CPUS; ++c) {
        for (uint32_t s = 0U; s < BHARAT_IPC_ENDPOINTS_PER_CORE; ++s) {
            ipc_endpoint_t *ep = &g_endpoints[c][s];
            if (ep->in_use == 0U) continue;
            bool unlinked = false;
            spin_lock(&ep->lock);
            if (ep->in_use != 0U) {
                if (ipc_wait_queue_remove(&ep->senders, thread) ||
                    ipc_wait_queue_remove(&ep->receivers, thread)) {
                    if (ep->queued_msgs > 0U) {
                        ep->queued_msgs--;
                    }
                    thread->ipc_wakeup_reason = (cancel_reason != 0) ? cancel_reason : IPC_ERR_CANCELLED;
                    thread->ipc_deadline_ticks = 0U;
                    unlinked = true;
                }
                ipc_endpoint_try_reclaim_locked(ep);
            }
            spin_unlock(&ep->lock);
            if (unlinked) {
                sched_wakeup(thread);
            }
        }
    }
}

uint32_t ipc_endpoint_active_count_for_core(uint32_t core_id) {
    if (core_id >= MAX_CPUS) return 0U;
    uint32_t count = 0U;
    for (uint32_t i = 0U; i < BHARAT_IPC_ENDPOINTS_PER_CORE; ++i) {
        if (g_endpoints[core_id][i].in_use != 0U) {
            count++;
        }
    }
    return count;
}

/* Frees an endpoint that nobody has a capability to. */
static void ipc_endpoint_abandon(ipc_endpoint_t *ep) {
    spin_lock(&ep->lock);
    if (ep->in_use != 0U) ipc_endpoint_give_back_locked(ep);
    ep->state = IPC_ENDPOINT_STATE_FREE;
    spin_unlock(&ep->lock);
}

int ipc_endpoint_create(capability_table_t* table, uint32_t* out_send_cap, uint32_t* out_recv_cap) {
    if (!table || !out_send_cap || !out_recv_cap) {
        return IPC_ERR_INVALID;
    }

    uint32_t owner_core = hal_cpu_get_id();
    if (owner_core >= MAX_CPUS || table->owner_core != owner_core) {
        return IPC_ERR_PERM;
    }
    if (mem_account_take_object(table->account, MEM_ACCOUNT_ENDPOINTS) != K_OK) {
        return IPC_ERR_QUOTA;
    }

    for (uint32_t i = 0U; i < BHARAT_IPC_ENDPOINTS_PER_CORE; ++i) {
        ipc_endpoint_t *ep = &g_endpoints[owner_core][i];
        spin_lock(&ep->lock);
        if (ep->in_use != 0U) {
            spin_unlock(&ep->lock);
            continue;
        }
        ep->state = IPC_ENDPOINT_STATE_READY;
        ep->generation++;
        if (ep->generation == 0U) {
            ep->generation = 1U;
        }
        ep->owner_core = owner_core;
        ep->send_cap_refs = 0U;
        ep->recv_cap_refs = 0U;
        ep->active_claims = 0U;
        ep->queued_msgs = 0U;
        ep->dropped_msgs = 0U;
        ep->timeouts = 0U;
        ep->receiver_core = 0U;
        ep->notified = false;
        ipc_endpoint_clear_msg_locked(ep);
        sched_wait_queue_init(&ep->senders);
        sched_wait_queue_init(&ep->receivers);
        ep->account = mem_account_get(table->account);
        ep->in_use = 1U;
        spin_unlock(&ep->lock);

        uint64_t obj_ref = endpoint_make_ref(owner_core, i, ep->generation);

        if (cap_table_grant(table, CAP_TYPE_ENDPOINT, obj_ref,
                            CAP_RIGHT_ENDPOINT_SEND | CAP_RIGHT_DELEGATE,
                            out_send_cap) != 0) {
            ipc_endpoint_abandon(ep);
            return IPC_ERR_NO_SPACE;
        }

        if (cap_table_grant(table, CAP_TYPE_ENDPOINT, obj_ref,
                            CAP_RIGHT_ENDPOINT_RECEIVE | CAP_RIGHT_DELEGATE,
                            out_recv_cap) != 0) {
            cap_table_revoke(table, *out_send_cap);
            ipc_endpoint_abandon(ep);
            return IPC_ERR_NO_SPACE;
        }

        return IPC_OK;
    }

    mem_account_give_object(table->account, MEM_ACCOUNT_ENDPOINTS);
    return IPC_ERR_NO_SPACE;
}

/* Looks up the caller's capability as the CPU may use it that the caller is on. This may
 * wait, and may take the caller home: see cap_use_here(). */
static int ipc_lookup_endpoint(capability_table_t *table, uint32_t cap, cap_rights_mask_t right,
                               capability_entry_t *out) {
    if (cap_use_here(&table, &cap) != K_OK ||
        cap_table_lookup(table, cap, CAP_TYPE_ENDPOINT, right, out) != 0) {
        return IPC_ERR_PERM;
    }
    return IPC_OK;
}

static int ipc_capture_reply_cap(capability_table_t *table, uint32_t cap,
                                 cap_rights_mask_t rights, bh_cap_locator_t *out) {
    capability_entry_t entry;
    if (cap_use_here(&table, &cap) != K_OK ||
        cap_table_lookup(table, cap, CAP_TYPE_ENDPOINT, CAP_RIGHT_ENDPOINT_SEND, &entry) != 0 ||
        bh_cap_transfer_capture(table, cap, rights, out) != K_OK) {
        return IPC_ERR_CAP_TRANSFER_NOT_ALLOWED;
    }
    return IPC_OK;
}

static bool ipc_is_at_home(const capability_table_t *table) {
    return table->owner_core == hal_cpu_get_id();
}

static inline int ipc_send(capability_table_t* table, uint32_t send_cap, const void* payload, uint32_t payload_len, uint64_t timeout_ticks, uint32_t cap_to_send, uint64_t cap_send_rights, const ipc_provenance_t* provenance) {
    if (!table || !payload || payload_len == 0U) {
        return IPC_ERR_INVALID;
    }

    const bool began_away = !ipc_is_at_home(table);
    capability_entry_t e;
    if (ipc_lookup_endpoint(table, send_cap, CAP_RIGHT_ENDPOINT_SEND, &e) != IPC_OK) {
        return IPC_ERR_PERM;
    }

    ipc_endpoint_t* ep = endpoint_by_ref(e.object_ref);
    if (!ep) {
        return IPC_ERR_INVALID;
    }

    if (payload_len > sizeof(ep->msg.payload)) {
        return IPC_ERR_INVALID;
    }

    uint32_t reply_cap_to_send = (provenance != NULL) ? provenance->reply_cap_to_send : 0U;
    uint64_t reply_cap_rights = (provenance != NULL) ? provenance->reply_cap_send_rights : 0U;

    // Slot 0: Primary / authority capability
    bh_cap_locator_t transfer_source = {0};
    cap_type_t transferred_type = CAP_TYPE_NONE;
    if (cap_to_send != 0U) {
        if (cap_go_home(table) != K_OK) { /* there may be no copies of its type */
            return IPC_ERR_CAP_TRANSFER_NOT_ALLOWED;
        }
        capability_entry_t sent_entry;
        if (cap_table_lookup(table, cap_to_send, CAP_TYPE_NONE, cap_send_rights, &sent_entry) == 0) {
            transferred_type = sent_entry.type;
            if (cap_send_rights == 0U) {
                cap_send_rights = sent_entry.rights;
            }
        }
        if (bh_cap_transfer_capture(table, cap_to_send, cap_send_rights,
                                    &transfer_source) != K_OK) {
            return IPC_ERR_CAP_TRANSFER_NOT_ALLOWED;
        }
    }

    // Slot 1: Dedicated RPC reply send capability (must be CAP_TYPE_ENDPOINT with SEND only)
    bh_cap_locator_t reply_transfer_source = {0};
    if (reply_cap_to_send != 0U) {
        if (reply_cap_rights == 0U) {
            reply_cap_rights = CAP_RIGHT_ENDPOINT_SEND;
        }
        if ((reply_cap_rights & CAP_RIGHT_ENDPOINT_SEND) == 0U ||
            (reply_cap_rights & (CAP_RIGHT_ENDPOINT_RECEIVE | CAP_RIGHT_DELEGATE)) != 0U) {
            return IPC_ERR_CAP_TRANSFER_NOT_ALLOWED;
        }
        if (ipc_capture_reply_cap(table, reply_cap_to_send, reply_cap_rights,
                                  &reply_transfer_source) != IPC_OK) {
            return IPC_ERR_CAP_TRANSFER_NOT_ALLOWED;
        }
    }

    bh_cap_offer_t offer = {0};
    bh_cap_offer_t reply_offer = {0};
    uint64_t deadline = ipc_wait_deadline(timeout_ticks);
    /* Away from home the work on the capabilities to send may have waited for that CPU */
    bool waited = began_away && (cap_to_send != 0U || reply_cap_to_send != 0U);
    for (;; waited = true) {
        /* Blocking never preserves authorization: check the caller's current
         * generation and rights again after every wait, before touching the endpoint.
         * These checks may wait too, except for the last one once it has its answer. */
        if (waited) {
            uint64_t ticks_left = ipc_ticks_until(deadline);
            capability_entry_t current_endpoint;
            if (cap_to_send != 0U &&
                bh_cap_transfer_capture(table, cap_to_send, cap_send_rights,
                                        &transfer_source) != K_OK) {
                return IPC_ERR_CAP_TRANSFER_NOT_ALLOWED;
            }
            if (reply_cap_to_send != 0U &&
                ipc_capture_reply_cap(table, reply_cap_to_send, reply_cap_rights,
                                      &reply_transfer_source) != IPC_OK) {
                return IPC_ERR_CAP_TRANSFER_NOT_ALLOWED;
            }
            if (ipc_lookup_endpoint(table, send_cap, CAP_RIGHT_ENDPOINT_SEND,
                                    &current_endpoint) != IPC_OK ||
                current_endpoint.object_ref != e.object_ref) {
                return IPC_ERR_PERM;
            }
            deadline = ipc_wait_deadline(ticks_left);
        }
        const uint32_t receiver = __atomic_load_n(&ep->receiver_core, __ATOMIC_RELAXED);
        if (receiver != 0U && cap_to_send != 0U) {
            bh_cap_transfer_offer(&transfer_source, cap_send_rights, receiver - 1U, &offer);
        }
        if (receiver != 0U && reply_cap_to_send != 0U) {
            bh_cap_transfer_offer(&reply_transfer_source, reply_cap_rights, receiver - 1U,
                                  &reply_offer);
        }
        spin_lock(&ep->lock);

        if (!endpoint_is(ep, e.object_ref) || ep->state != IPC_ENDPOINT_STATE_READY) {
            spin_unlock(&ep->lock);
            return IPC_ERR_CLOSED;
        }

        if (ipc_may_put(ep)) {
            break;
        }
        if (timeout_ticks == 0) {
            ep->dropped_msgs++;
            spin_unlock(&ep->lock);
            return IPC_ERR_WOULD_BLOCK;
        }

        if (timeout_ticks != UINT64_MAX && sched_get_ticks() >= deadline) {
            ep->timeouts++;
            spin_unlock(&ep->lock);
            return IPC_ERR_TIMEOUT;
        }
        bh_thread_t* cur = sched_current_thread();
        if (!cur) {
            spin_unlock(&ep->lock);
            return IPC_ERR_WOULD_BLOCK;
        }
        cur->ipc_wakeup_reason = IPC_OK;
        if (timeout_ticks != UINT64_MAX) {
            cur->ipc_deadline_ticks = deadline;
        } else {
            cur->ipc_deadline_ticks = 0;
        }
        ipc_add_sender(ep, cur);
        ep->queued_msgs++;
        spin_unlock(&ep->lock);
        sched_block();

        if (cur->ipc_wakeup_reason != IPC_OK) {
            spin_lock(&ep->lock);
            bool was_queued = ipc_wait_queue_remove(&ep->senders, cur);
            if (cur->ipc_wakeup_reason == IPC_ERR_TIMEOUT) {
                ep->timeouts++;
                if (was_queued || ep->queued_msgs > 0U) {
                    ep->queued_msgs--;
                }
            }
            ipc_endpoint_try_reclaim_locked(ep);
            spin_unlock(&ep->lock);
            return cur->ipc_wakeup_reason;
        } else {
            spin_lock(&ep->lock);
            if (ep->queued_msgs > 0U) {
                ep->queued_msgs--;
            }
            spin_unlock(&ep->lock);
        }
    }

    memcpy(ep->msg.payload, payload, payload_len);
    ep->msg.msg_len = payload_len;

    // Store primary capability transfer metadata
    if (cap_to_send != 0U) {
        ep->msg.cap_transfer_id = cap_to_send;
        ep->msg.cap_transfer_rights = cap_send_rights;
        ep->cap_transfer_source = transfer_source;
        ep->cap_offer = offer;
    } else {
        ep->msg.cap_transfer_id = 0U;
        ep->msg.cap_transfer_rights = 0U;
        ep->cap_transfer_source = (bh_cap_locator_t){0};
    }

    // Store dedicated reply capability transfer metadata
    if (reply_cap_to_send != 0U) {
        ep->reply_cap_transfer_id = reply_cap_to_send;
        ep->reply_cap_transfer_rights = reply_cap_rights;
        ep->reply_cap_transfer_source = reply_transfer_source;
        ep->reply_cap_offer = reply_offer;
    } else {
        ep->reply_cap_transfer_id = 0U;
        ep->reply_cap_transfer_rights = 0U;
        ep->reply_cap_transfer_source = (bh_cap_locator_t){0};
    }

    // Capture and bind immutable kernel-owned provenance
    if (provenance != NULL && provenance->has_provenance) {
        ep->provenance = *provenance;
        ep->provenance.delivery_generation = ep->generation;
        ep->provenance.cap_type = transferred_type;
        ep->provenance.cap_rights = cap_send_rights;
        ep->provenance.has_provenance = 1U;
    } else {
        ep->provenance = (ipc_provenance_t){
            .delivery_generation = ep->generation,
            .cap_type = transferred_type,
            .cap_rights = cap_send_rights,
            .has_provenance = 0U,
        };
    }

    ep->has_msg = 1U;
    ipc_put_done(ep);

    bh_thread_t* recv = sched_wait_queue_dequeue(&ep->receivers);
#if SCHED_HAS_LOANS
    ipc_stamp_request(ep, reply_cap_to_send != 0U);
    ep->call = 0U; /* whoever waits here has its answer */
    const uint64_t served_by = ipc_end_loan_locked(ep);
#endif
    spin_unlock(&ep->lock);

#if SCHED_HAS_LOANS
    if (reply_cap_to_send != 0U) ipc_offer_loan(recv, e.object_ref);
#endif
    if (recv != NULL) {
        recv->ipc_wakeup_reason = IPC_OK;
        recv->ipc_deadline_ticks = 0;
        sched_wakeup(recv);
    }
#if SCHED_HAS_LOANS
    ipc_tell_loan_is_over(served_by);
#endif

    return IPC_OK;
}

#if defined(BHARAT_IPC_URGENT_REQUESTS)
void ipc_endpoint_give_place_on(bh_thread_t *thread) {
    if (!thread || thread->ipc_place == 0U) return;
    ipc_endpoint_t *ep = endpoint_lock_ref(thread->ipc_place);
    thread->ipc_place = 0U;
    if (!ep) return;
    bh_thread_t *sender = NULL;
    if (ep->place_for == thread->thread_id) sender = ipc_next_sender(ep);
    spin_unlock(&ep->lock);
    if (sender) {
        sender->ipc_wakeup_reason = IPC_OK;
        sender->ipc_deadline_ticks = 0U;
        sched_wakeup(sender);
    }
}
#endif

int ipc_endpoint_send_ex(capability_table_t* table, uint32_t send_cap, const void* payload, uint32_t payload_len, uint64_t timeout_ticks, uint32_t cap_to_send, uint64_t cap_send_rights, const ipc_provenance_t* provenance) {
    const int status = ipc_send(table, send_cap, payload, payload_len, timeout_ticks, cap_to_send,
                                cap_send_rights, provenance);
#if defined(BHARAT_IPC_URGENT_REQUESTS)
    /* It may have been woken to send, and then given up */
    if (status != IPC_OK) ipc_endpoint_give_place_on(sched_current_thread());
#endif
    return status;
}

int ipc_endpoint_send(capability_table_t* table, uint32_t send_cap, const void* payload, uint32_t payload_len, uint64_t timeout_ticks, uint32_t cap_to_send, uint64_t cap_send_rights) {
    return ipc_endpoint_send_ex(table, send_cap, payload, payload_len, timeout_ticks, cap_to_send, cap_send_rights, NULL);
}

static inline int ipc_receive(capability_table_t* table, uint32_t recv_cap, void* out_payload, uint32_t out_payload_capacity, uint32_t* out_received_len, uint64_t timeout_ticks, uint32_t* out_received_cap) {
    if (!table || !out_payload || out_payload_capacity == 0U || !out_received_len) {
        return IPC_ERR_INVALID;
    }

    *out_received_len = 0U;
    if (out_received_cap != NULL) {
        *out_received_cap = 0U;
    }
    capability_entry_t e;
    if (ipc_lookup_endpoint(table, recv_cap, CAP_RIGHT_ENDPOINT_RECEIVE, &e) != IPC_OK) {
        return IPC_ERR_PERM;
    }

    ipc_endpoint_t* ep = endpoint_by_ref(e.object_ref);
    if (!ep) {
        return IPC_ERR_INVALID;
    }

#if SCHED_HAS_LOANS
    ipc_receive_begins(e.object_ref);
#endif
    uint64_t deadline = ipc_wait_deadline(timeout_ticks);
    for (bool waited = false;; waited = true) {
        /* Blocking never preserves authorization: check the caller's current
         * generation and rights again after every wait, before touching the endpoint. */
        if (waited) {
            uint64_t ticks_left = ipc_ticks_until(deadline);
            capability_entry_t current_endpoint;
            if (ipc_lookup_endpoint(table, recv_cap, CAP_RIGHT_ENDPOINT_RECEIVE,
                                    &current_endpoint) != IPC_OK ||
                current_endpoint.object_ref != e.object_ref) {
                return IPC_ERR_PERM;
            }
            deadline = ipc_wait_deadline(ticks_left);
        }
        spin_lock(&ep->lock);

        if (!endpoint_is(ep, e.object_ref) || ep->state != IPC_ENDPOINT_STATE_READY) {
            spin_unlock(&ep->lock);
            return IPC_ERR_CLOSED;
        }

        if (ep->notified) { /* before a message, so that a busy endpoint does not hide it */
            ep->notified = false;
            spin_unlock(&ep->lock);
            return IPC_ERR_NOTIFIED;
        }
        if (ep->has_msg == 1U) {
            if (!ipc_message_has_caps(ep) || ipc_is_at_home(table)) {
                break;
            }
            /* Only the home CPU can add capabilities to the caller's CSpace. The message
             * stays for whoever comes first. */
            spin_unlock(&ep->lock);
            uint64_t ticks_left = ipc_ticks_until(deadline);
            if (cap_go_home(table) != K_OK) {
                return IPC_ERR_CAP_INSTALL_FAILED;
            }
            deadline = ipc_wait_deadline(ticks_left);
            continue;
        }
        if (timeout_ticks == 0) {
            spin_unlock(&ep->lock);
            return IPC_ERR_WOULD_BLOCK;
        }

        if (timeout_ticks != UINT64_MAX && sched_get_ticks() >= deadline) {
            ep->timeouts++;
            spin_unlock(&ep->lock);
            return IPC_ERR_TIMEOUT;
        }
        bh_thread_t* cur = sched_current_thread();
        if (!cur) {
            spin_unlock(&ep->lock);
            return IPC_ERR_WOULD_BLOCK;
        }
        cur->ipc_wakeup_reason = IPC_OK;
        if (timeout_ticks != UINT64_MAX) {
            cur->ipc_deadline_ticks = deadline;
        } else {
            cur->ipc_deadline_ticks = 0;
        }
        ipc_wait_queue_add(&ep->receivers, cur);
        ep->queued_msgs++;
        spin_unlock(&ep->lock);
        sched_block();

        if (cur->ipc_wakeup_reason != IPC_OK) {
            spin_lock(&ep->lock);
            bool was_queued = ipc_wait_queue_remove(&ep->receivers, cur);
            if (cur->ipc_wakeup_reason == IPC_ERR_TIMEOUT) {
                ep->timeouts++;
                if (was_queued || ep->queued_msgs > 0U) {
                    ep->queued_msgs--;
                }
            }
            ipc_endpoint_try_reclaim_locked(ep);
            spin_unlock(&ep->lock);
            return cur->ipc_wakeup_reason;
        } else {
            spin_lock(&ep->lock);
            if (ep->queued_msgs > 0U) {
                ep->queued_msgs--;
            }
            spin_unlock(&ep->lock);
        }
    }

    if (out_payload_capacity < ep->msg.msg_len) {
        spin_unlock(&ep->lock);
        return IPC_ERR_NO_SPACE;
    }

    // Claim message and pin active_claims before dropping endpoint lock
    ep->has_msg = 2U;
    ep->active_claims++;
    bh_cap_locator_t source = ep->cap_transfer_source;
    uint64_t transfer_rights = ep->msg.cap_transfer_rights;
    uint32_t transfer_id = ep->msg.cap_transfer_id;
    spin_unlock(&ep->lock);

    uint32_t newly_installed_cap_id = 0U;
    kstatus_t install_ret = K_OK;
    if (transfer_id != 0U && out_received_cap != NULL) {
        install_ret = bh_cap_transfer_install(&source, table, transfer_rights,
                                              &newly_installed_cap_id);
    }

    spin_lock(&ep->lock);
    if (ep->active_claims > 0U) {
        ep->active_claims--;
    }

    if (ep->state != IPC_ENDPOINT_STATE_READY) {
        ipc_endpoint_clear_msg_locked(ep);
        ipc_endpoint_try_reclaim_locked(ep);
        spin_unlock(&ep->lock);
        if (newly_installed_cap_id != 0U) {
            cap_table_revoke(table, newly_installed_cap_id);
        }
        return IPC_ERR_CLOSED;
    }

    if (install_ret == K_ERR_NO_RESOURCES) {
        // Receiver table saturation is retryable; preserve the pending message.
        ep->has_msg = 1U;
        bh_thread_t *receiver = sched_wait_queue_dequeue(&ep->receivers);
        spin_unlock(&ep->lock);
        if (receiver != NULL) {
            receiver->ipc_wakeup_reason = IPC_OK;
            receiver->ipc_deadline_ticks = 0U;
            sched_wakeup(receiver);
        }
        return IPC_ERR_CAP_INSTALL_FAILED;
    }
    if (install_ret != K_OK) {
        ipc_endpoint_clear_msg_locked(ep);
        bh_thread_t *sender = ipc_next_sender(ep);
        spin_unlock(&ep->lock);
        if (sender != NULL) {
            sender->ipc_wakeup_reason = IPC_OK;
            sender->ipc_deadline_ticks = 0;
            sched_wakeup(sender);
        }
        return IPC_ERR_CAP_INSTALL_FAILED;
    }

    // Phase 2: Commit message consumption
    memcpy(out_payload, ep->msg.payload, ep->msg.msg_len);

    *out_received_len = ep->msg.msg_len;
    if (out_received_cap) {
        *out_received_cap = newly_installed_cap_id;
    }

    ipc_endpoint_clear_msg_locked(ep);

    bh_thread_t* sender = ipc_next_sender(ep);
    spin_unlock(&ep->lock);

    if (sender != NULL) {
        sender->ipc_wakeup_reason = IPC_OK;
        sender->ipc_deadline_ticks = 0;
        sched_wakeup(sender);
    }

    return IPC_OK;
}

int ipc_endpoint_receive(capability_table_t* table, uint32_t recv_cap, void* out_payload, uint32_t out_payload_capacity, uint32_t* out_received_len, uint64_t timeout_ticks, uint32_t* out_received_cap) {
    const int status = ipc_receive(table, recv_cap, out_payload, out_payload_capacity,
                                   out_received_len, timeout_ticks, out_received_cap);
#if SCHED_HAS_LOANS
    ipc_receive_ends();
#endif
    return status;
}

static inline int ipc_receive_envelope(capability_table_t* table, uint32_t recv_cap, void* out_payload, uint32_t out_payload_capacity, uint32_t* out_received_len, uint64_t timeout_ticks, bh_ipc_receive_envelope_v1_t* out_envelope) {
    if (!table || !out_payload || out_payload_capacity == 0U || !out_received_len || !out_envelope) {
        return IPC_ERR_INVALID;
    }

    *out_received_len = 0U;
    *out_envelope = (bh_ipc_receive_envelope_v1_t){0};
    out_envelope->version = BH_IPC_RECEIVE_ENVELOPE_VERSION_V1;
    out_envelope->struct_size = (uint32_t)sizeof(bh_ipc_receive_envelope_v1_t);

    capability_entry_t e;
    if (ipc_lookup_endpoint(table, recv_cap, CAP_RIGHT_ENDPOINT_RECEIVE, &e) != IPC_OK) {
        return IPC_ERR_PERM;
    }

    ipc_endpoint_t* ep = endpoint_by_ref(e.object_ref);
    if (!ep) {
        return IPC_ERR_INVALID;
    }

#if SCHED_HAS_LOANS
    ipc_receive_begins(e.object_ref);
#endif
    uint64_t deadline = ipc_wait_deadline(timeout_ticks);
    for (bool waited = false;; waited = true) {
        /* Blocking never preserves authorization: check the caller's current
         * generation and rights again after every wait, before touching the endpoint. */
        if (waited) {
            uint64_t ticks_left = ipc_ticks_until(deadline);
            capability_entry_t current_endpoint;
            if (ipc_lookup_endpoint(table, recv_cap, CAP_RIGHT_ENDPOINT_RECEIVE,
                                    &current_endpoint) != IPC_OK ||
                current_endpoint.object_ref != e.object_ref) {
                return IPC_ERR_PERM;
            }
            deadline = ipc_wait_deadline(ticks_left);
        }
        spin_lock(&ep->lock);

        if (!endpoint_is(ep, e.object_ref) || ep->state != IPC_ENDPOINT_STATE_READY) {
            spin_unlock(&ep->lock);
            return IPC_ERR_CLOSED;
        }

        if (ep->notified) { /* before a message, so that a busy endpoint does not hide it */
            ep->notified = false;
            spin_unlock(&ep->lock);
            return IPC_ERR_NOTIFIED;
        }
        if (ep->has_msg == 1U) {
            if (!ipc_message_has_caps(ep) || ipc_is_at_home(table)) {
                break;
            }
            /* Only the home CPU can add capabilities to the caller's CSpace. The message
             * stays for whoever comes first. */
            spin_unlock(&ep->lock);
            uint64_t ticks_left = ipc_ticks_until(deadline);
            if (cap_go_home(table) != K_OK) {
                return IPC_ERR_CAP_INSTALL_FAILED;
            }
            deadline = ipc_wait_deadline(ticks_left);
            continue;
        }
        if (timeout_ticks == 0) {
            spin_unlock(&ep->lock);
            return IPC_ERR_WOULD_BLOCK;
        }

        if (timeout_ticks != UINT64_MAX && sched_get_ticks() >= deadline) {
            ep->timeouts++;
            spin_unlock(&ep->lock);
            return IPC_ERR_TIMEOUT;
        }
        bh_thread_t* cur = sched_current_thread();
        if (!cur) {
            spin_unlock(&ep->lock);
            return IPC_ERR_WOULD_BLOCK;
        }
        cur->ipc_wakeup_reason = IPC_OK;
        if (timeout_ticks != UINT64_MAX) {
            cur->ipc_deadline_ticks = deadline;
        } else {
            cur->ipc_deadline_ticks = 0;
        }
        __atomic_store_n(&ep->receiver_core, table->owner_core + 1U, __ATOMIC_RELAXED);
        ipc_wait_queue_add(&ep->receivers, cur);
        ep->queued_msgs++;
        spin_unlock(&ep->lock);
        sched_block();

        if (cur->ipc_wakeup_reason != IPC_OK) {
            spin_lock(&ep->lock);
            bool was_queued = ipc_wait_queue_remove(&ep->receivers, cur);
            if (cur->ipc_wakeup_reason == IPC_ERR_TIMEOUT) {
                ep->timeouts++;
                if (was_queued || ep->queued_msgs > 0U) {
                    ep->queued_msgs--;
                }
            }
            ipc_endpoint_try_reclaim_locked(ep);
            spin_unlock(&ep->lock);
            return cur->ipc_wakeup_reason;
        } else {
            spin_lock(&ep->lock);
            if (ep->queued_msgs > 0U) {
                ep->queued_msgs--;
            }
            spin_unlock(&ep->lock);
        }
    }

    if (out_payload_capacity < ep->msg.msg_len) {
        spin_unlock(&ep->lock);
        return IPC_ERR_NO_SPACE;
    }

    // Claim message and pin active_claims before dropping endpoint lock
    ep->has_msg = 2U;
    ep->active_claims++;
    bh_cap_locator_t source = ep->cap_transfer_source;
    uint64_t transfer_rights = ep->msg.cap_transfer_rights;
    uint32_t transfer_id = ep->msg.cap_transfer_id;

    bh_cap_locator_t reply_source = ep->reply_cap_transfer_source;
    uint64_t reply_rights = ep->reply_cap_transfer_rights;
    uint32_t reply_id = ep->reply_cap_transfer_id;
    const bh_cap_offer_t offer = ep->cap_offer;
    const bh_cap_offer_t reply_offer = ep->reply_cap_offer;

    ipc_provenance_t prov = ep->provenance;
    spin_unlock(&ep->lock);

    uint32_t newly_installed_cap_id = 0U;
    uint32_t newly_installed_reply_cap_id = 0U;
    kstatus_t install_ret = K_OK;

    if (transfer_id != 0U) {
        install_ret = bh_cap_transfer_take(&source, &offer, table, transfer_rights,
                                           &newly_installed_cap_id);
    }

    if (install_ret == K_OK && reply_id != 0U) {
        install_ret = bh_cap_transfer_take(&reply_source, &reply_offer, table, reply_rights,
                                           &newly_installed_reply_cap_id);
        if (install_ret != K_OK && newly_installed_cap_id != 0U) {
            // Atomic rollback of Slot 0 if Slot 1 installation fails (Amendment D)
            cap_table_revoke(table, newly_installed_cap_id);
            newly_installed_cap_id = 0U;
        }
    }

    spin_lock(&ep->lock);
    if (ep->active_claims > 0U) {
        ep->active_claims--;
    }

    if (ep->state != IPC_ENDPOINT_STATE_READY) {
        ipc_endpoint_clear_msg_locked(ep);
        ipc_endpoint_try_reclaim_locked(ep);
        spin_unlock(&ep->lock);
        if (newly_installed_cap_id != 0U) {
            cap_table_revoke(table, newly_installed_cap_id);
        }
        if (newly_installed_reply_cap_id != 0U) {
            cap_table_revoke(table, newly_installed_reply_cap_id);
        }
        return IPC_ERR_CLOSED;
    }

    if (install_ret == K_ERR_NO_RESOURCES) {
        ep->has_msg = 1U;
        bh_thread_t *receiver = sched_wait_queue_dequeue(&ep->receivers);
        spin_unlock(&ep->lock);
        if (receiver != NULL) {
            receiver->ipc_wakeup_reason = IPC_OK;
            receiver->ipc_deadline_ticks = 0U;
            sched_wakeup(receiver);
        }
        return IPC_ERR_CAP_INSTALL_FAILED;
    }
    if (install_ret != K_OK) {
        ipc_endpoint_clear_msg_locked(ep);
        bh_thread_t *sender = ipc_next_sender(ep);
        spin_unlock(&ep->lock);
        if (sender != NULL) {
            sender->ipc_wakeup_reason = IPC_OK;
            sender->ipc_deadline_ticks = 0;
            sched_wakeup(sender);
        }
        return IPC_ERR_CAP_INSTALL_FAILED;
    }

    // Phase 2: Commit message consumption
    memcpy(out_payload, ep->msg.payload, ep->msg.msg_len);
    *out_received_len = ep->msg.msg_len;

    // Fill authenticated envelope
    out_envelope->version = BH_IPC_RECEIVE_ENVELOPE_VERSION_V1;
    out_envelope->struct_size = (uint32_t)sizeof(bh_ipc_receive_envelope_v1_t);
    out_envelope->valid_fields = 0U;

    if (prov.sender_pid != 0U) {
        out_envelope->sender_pid = prov.sender_pid;
        out_envelope->valid_fields |= BH_IPC_ENVELOPE_F_SENDER_PID;
    }
    if (prov.sender_process_object_id != 0U) {
        out_envelope->sender_process_object_id = prov.sender_process_object_id;
        out_envelope->valid_fields |= BH_IPC_ENVELOPE_F_SENDER_PROCESS_OBJECT;
    }
    if (prov.sender_cspace_id != 0U) {
        out_envelope->sender_cspace_id = prov.sender_cspace_id;
        out_envelope->valid_fields |= BH_IPC_ENVELOPE_F_SENDER_CSPACE;
    }
    out_envelope->sender_owner_core = prov.sender_owner_core;
    out_envelope->valid_fields |= BH_IPC_ENVELOPE_F_SENDER_OWNER_CORE;

    out_envelope->delivery_generation = prov.delivery_generation;
    out_envelope->valid_fields |= BH_IPC_ENVELOPE_F_DELIVERY_GENERATION;

    if (prov.boot_session_id != 0U) {
        out_envelope->boot_session_id = prov.boot_session_id;
        out_envelope->valid_fields |= BH_IPC_ENVELOPE_F_BOOT_SESSION;
    } else {
        out_envelope->boot_session_id = 0U;
    }

    if (prov.service_incarnation_id != 0U) {
        out_envelope->service_incarnation_id = prov.service_incarnation_id;
        out_envelope->valid_fields |= BH_IPC_ENVELOPE_F_SERVICE_INCARNATION;
    } else {
        out_envelope->service_incarnation_id = 0U;
    }

    if (reply_id != 0U) {
        /* Explicit 2-slot mode: Slot 0 is authority_cap, Slot 1 is reply_send_cap */
        out_envelope->reply_send_cap = newly_installed_reply_cap_id;
        if (newly_installed_reply_cap_id != 0U) {
            out_envelope->valid_fields |= BH_IPC_ENVELOPE_F_REPLY_SEND_CAP;
        }
        if (newly_installed_cap_id != 0U) {
            out_envelope->authority_cap = newly_installed_cap_id;
            out_envelope->authority_object_type = (uint32_t)prov.cap_type;
            out_envelope->authority_rights = transfer_rights;
            out_envelope->valid_fields |= BH_IPC_ENVELOPE_F_AUTHORITY_CAP;
        } else {
            out_envelope->authority_cap = 0U;
            out_envelope->authority_object_type = 0U;
            out_envelope->authority_rights = 0U;
        }
    } else if (newly_installed_cap_id != 0U) {
        /* Single-slot mode: preserve existing classification */
        if (prov.cap_type == CAP_TYPE_ENDPOINT &&
            (prov.cap_rights & CAP_RIGHT_ENDPOINT_SEND) != 0U &&
            (prov.cap_rights & CAP_RIGHT_ENDPOINT_RECEIVE) == 0U) {
            out_envelope->reply_send_cap = newly_installed_cap_id;
            out_envelope->authority_cap = 0U;
            out_envelope->authority_object_type = 0U;
            out_envelope->authority_rights = 0U;
            out_envelope->valid_fields |= BH_IPC_ENVELOPE_F_REPLY_SEND_CAP;
        } else {
            out_envelope->reply_send_cap = 0U;
            out_envelope->authority_cap = newly_installed_cap_id;
            out_envelope->authority_object_type = (uint32_t)prov.cap_type;
            out_envelope->authority_rights = transfer_rights;
            out_envelope->valid_fields |= BH_IPC_ENVELOPE_F_AUTHORITY_CAP;
        }
    } else {
        out_envelope->authority_cap = 0U;
        out_envelope->reply_send_cap = 0U;
        out_envelope->authority_object_type = 0U;
        out_envelope->authority_rights = 0U;
    }
    out_envelope->reserved0 = 0U;
    out_envelope->message_id = 0U;

#if SCHED_HAS_LOANS
    const uint64_t call = ep->msg_call;
    const uint32_t call_number = ep->msg_call_number;
#endif
    ipc_endpoint_clear_msg_locked(ep);

    bh_thread_t* sender = ipc_next_sender(ep);
    spin_unlock(&ep->lock);

#if SCHED_HAS_LOANS
    if (reply_id != 0U) ipc_take_loan(call, call_number, e.object_ref);
#endif
    if (sender != NULL) {
        sender->ipc_wakeup_reason = IPC_OK;
        sender->ipc_deadline_ticks = 0;
        sched_wakeup(sender);
    }

    return IPC_OK;
}

int ipc_endpoint_receive_envelope(capability_table_t* table, uint32_t recv_cap, void* out_payload, uint32_t out_payload_capacity, uint32_t* out_received_len, uint64_t timeout_ticks, bh_ipc_receive_envelope_v1_t* out_envelope) {
    const int status = ipc_receive_envelope(table, recv_cap, out_payload, out_payload_capacity,
                                            out_received_len, timeout_ticks, out_envelope);
#if SCHED_HAS_LOANS
    ipc_receive_ends();
#endif
    return status;
}
