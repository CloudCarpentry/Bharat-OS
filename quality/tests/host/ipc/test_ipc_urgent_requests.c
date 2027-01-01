/* Who sends next when several programs ask one service, see ADR-062. The endpoint code is real. The
 * threads are contexts of this process, and the test chooses which one runs. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ucontext.h>

#include "capability/cap_access.h"
#include "ipc_endpoint.h"
#include "mm/mem_account.h"
#include "sched/sched.h"

#define THREADS 6U
#define STACK 65536U

typedef struct {
    bh_thread_t thread;
    ucontext_t context;
    char stack[STACK];
    uint32_t number; /* what it sends */
    uint64_t timeout;
    int status;
    bool done;
} sender_t;

static sender_t g_senders[THREADS];
static sender_t *g_current; /* or NULL: the service, which never waits here */
static ucontext_t g_test;
static uint64_t g_ticks;
static uint64_t g_endpoint;
static bool g_may_send;
static uint32_t g_send_cap;
static uint32_t g_receive_cap;
static capability_table_t g_table;

uint32_t hal_cpu_get_id(void) { return 0U; }
uint64_t sched_get_ticks(void) { return g_ticks; }
bh_thread_t *sched_current_thread(void) { return g_current ? &g_current->thread : NULL; }
void sched_block(void) {
    sender_t *self = g_current;
    g_current = NULL;
    swapcontext(&self->context, &g_test);
}
void sched_wakeup(bh_thread_t *thread) {
    assert(thread->state == THREAD_STATE_BLOCKED);
    thread->state = THREAD_STATE_READY;
}
void sched_wait_queue_init(wait_queue_t *queue) { *queue = (wait_queue_t){0}; }
void sched_wait_queue_enqueue(wait_queue_t *queue, bh_thread_t *thread) {
    (void)queue; (void)thread;
    assert(!"senders have an order, and the service does not wait");
}
/* As in sched_wait.c */
bh_thread_t *sched_wait_queue_dequeue(wait_queue_t *queue) {
    while (queue->head && queue->head->state != THREAD_STATE_BLOCKED) queue->head = queue->head->next_waiter;
    bh_thread_t *thread = queue->head;
    if (thread) queue->head = thread->next_waiter;
    if (!queue->head) queue->tail = NULL;
    if (thread) thread->next_waiter = NULL;
    return thread;
}

int cap_table_grant(capability_table_t *table, cap_type_t type, uint64_t object, cap_rights_mask_t rights,
                    uint32_t *out_cap) {
    (void)table; (void)type;
    g_endpoint = object;
    *out_cap = rights & CAP_RIGHT_ENDPOINT_RECEIVE ? 2U : 1U;
    return 0;
}
int cap_table_lookup(const capability_table_t *table, uint32_t cap, cap_type_t type, cap_rights_mask_t rights,
                     capability_entry_t *out) {
    (void)table; (void)type; (void)rights;
    if (cap == 1U && !g_may_send) return -1;
    *out = (capability_entry_t){.type = CAP_TYPE_ENDPOINT, .object_ref = g_endpoint};
    return 0;
}

kstatus_t cap_use_here(capability_table_t **table, uint32_t *cap) { (void)table; (void)cap; return K_OK; }
kstatus_t cap_go_home(const capability_table_t *home) { (void)home; return K_OK; }
void arch_cpu_relax(void) {}
void kfree(void *allocation) { (void)allocation; }

/* No message here has a capability with it */
int cap_table_revoke(capability_table_t *table, uint32_t cap) { (void)table; (void)cap; abort(); }
kstatus_t bh_cap_transfer_capture(capability_table_t *table, uint32_t cap, cap_rights_mask_t rights,
                                  bh_cap_locator_t *out) {
    (void)table; (void)cap; (void)rights; (void)out;
    abort();
}
kstatus_t bh_cap_transfer_install(const bh_cap_locator_t *from, capability_table_t *to,
                                  cap_rights_mask_t rights, uint32_t *out) {
    (void)from; (void)to; (void)rights; (void)out;
    abort();
}
void bh_cap_transfer_offer(const bh_cap_locator_t *from, cap_rights_mask_t rights, uint32_t core,
                           bh_cap_offer_t *out) {
    (void)from; (void)rights; (void)core; (void)out;
    abort();
}
kstatus_t bh_cap_transfer_take(const bh_cap_locator_t *from, const bh_cap_offer_t *offer,
                               capability_table_t *to, cap_rights_mask_t rights, uint32_t *out) {
    (void)from; (void)offer; (void)to; (void)rights; (void)out;
    abort();
}

static void send(void) {
    sender_t *self = g_current;
    self->status = ipc_endpoint_send(&g_table, g_send_cap, &self->number, sizeof(self->number),
                                     self->timeout, 0U, 0U);
    self->done = true;
    g_current = NULL;
    setcontext(&g_test);
}

static void run(uint32_t i) {
    sender_t *sender = &g_senders[i];
    assert(!sender->done && sender->thread.state != THREAD_STATE_BLOCKED);
    sender->thread.state = THREAD_STATE_RUNNING;
    g_current = sender;
    swapcontext(&g_test, &sender->context);
}

static void ask(uint32_t i, uint32_t priority, uint64_t timeout) {
    sender_t *sender = &g_senders[i];
    memset(&sender->thread, 0, sizeof(sender->thread));
    sender->thread.thread_id = 100U + i;
    sender->thread.priority = priority;
    sender->number = i;
    sender->timeout = timeout;
    sender->done = false;
    getcontext(&sender->context);
    sender->context.uc_stack.ss_sp = sender->stack;
    sender->context.uc_stack.ss_size = STACK;
    makecontext(&sender->context, send, 0);
    run(i);
}

static bool sent(uint32_t i) { return g_senders[i].done && g_senders[i].status == IPC_OK; }
static bool waits(uint32_t i) { return !g_senders[i].done && g_senders[i].thread.state == THREAD_STATE_BLOCKED; }
static bool woken(uint32_t i) { return !g_senders[i].done && g_senders[i].thread.state == THREAD_STATE_READY; }

/* The number in the next message, or THREADS if there is none */
static uint32_t serve(void) {
    uint32_t number = THREADS, length = 0U;
    const int status = ipc_endpoint_receive(&g_table, g_receive_cap, &number, sizeof(number), &length, 0U, NULL);
    assert(status == IPC_OK || status == IPC_ERR_WOULD_BLOCK);
    return number;
}

/* The one with number 0 has the place for a message */
static void begin(void) {
    if (g_receive_cap != 0U) assert(ipc_endpoint_owner_close(&g_table, g_receive_cap) == IPC_OK);
    g_may_send = true;
    assert(ipc_endpoint_create(&g_table, &g_send_cap, &g_receive_cap) == IPC_OK);
    ask(0U, 5U, UINT64_MAX);
    assert(sent(0U));
}

static void test_urgent_ones_go_first(void) {
    begin();
    ask(1U, 5U, UINT64_MAX);
    ask(2U, 9U, UINT64_MAX);
    ask(3U, 5U, UINT64_MAX);
    ask(4U, 20U, UINT64_MAX);
    ask(5U, 9U, UINT64_MAX);
    static const uint32_t order[] = {4U, 2U, 5U, 1U, 3U};
    assert(serve() == 0U);
    for (uint32_t i = 0; i < 5U; ++i) {
        for (uint32_t k = i + 1U; k < 5U; ++k) assert(waits(order[k]));
        run(order[i]);
        assert(sent(order[i]) && serve() == order[i]);
    }
    assert(serve() == THREADS);
}

static void test_the_place_is_kept(void) {
    begin();
    ask(1U, 9U, UINT64_MAX);
    assert(serve() == 0U && woken(1U));
    ask(2U, 9U, UINT64_MAX); /* comes before the other one runs */
    ask(3U, 9U, 0U);
    assert(waits(2U) && g_senders[3].done && g_senders[3].status == IPC_ERR_WOULD_BLOCK);
    assert(serve() == THREADS);
    run(1U);
    assert(sent(1U) && serve() == 1U && woken(2U));
    run(2U);
    assert(sent(2U) && serve() == 2U);
}

/* The one that is woken may not get its CPU for long. It is next after that, before its equals. */
static void test_a_more_urgent_one_takes_the_place(void) {
    begin();
    ask(1U, 9U, UINT64_MAX);
    ask(2U, 9U, UINT64_MAX);
    assert(serve() == 0U && woken(1U));
    ask(3U, 20U, UINT64_MAX);
    assert(sent(3U));
    run(1U);
    assert(waits(1U) && waits(2U));
    assert(serve() == 3U && woken(1U) && waits(2U));
    run(1U);
    assert(sent(1U) && serve() == 1U && woken(2U));
    run(2U);
    assert(sent(2U) && serve() == 2U);
}

/* The service is faster than the one that lost the place */
static void test_who_lost_the_place_finds_it_free(void) {
    begin();
    ask(1U, 9U, UINT64_MAX);
    ask(2U, 5U, UINT64_MAX);
    assert(serve() == 0U && woken(1U));
    ask(3U, 20U, UINT64_MAX);
    assert(sent(3U) && serve() == 3U && woken(2U)); /* now kept for a less urgent one */
    run(1U);
    assert(sent(1U) && serve() == 1U);
    run(2U);
    assert(sent(2U) && serve() == 2U);
}

static void test_who_gives_up_lets_the_next_one_go(void) {
    begin();
    ask(1U, 9U, UINT64_MAX);
    ask(2U, 5U, UINT64_MAX);
    assert(serve() == 0U && woken(1U) && waits(2U));
    g_may_send = false; /* taken away while it waited */
    run(1U);
    assert(g_senders[1].done && g_senders[1].status == IPC_ERR_PERM && woken(2U));
    g_may_send = true;
    run(2U);
    assert(sent(2U) && serve() == 2U);
}

static void test_who_ends_lets_the_next_one_go(void) {
    begin();
    ask(1U, 9U, UINT64_MAX);
    ask(2U, 5U, UINT64_MAX);
    assert(serve() == 0U && woken(1U) && waits(2U));
    ipc_endpoint_give_place_on(&g_senders[1].thread); /* as thread_destroy() does */
    assert(woken(2U));
    ipc_endpoint_give_place_on(&g_senders[1].thread); /* nothing any more */
    run(2U);
    assert(sent(2U) && serve() == 2U);

    begin();
    ask(1U, 9U, UINT64_MAX);
    assert(serve() == 0U && woken(1U));
    ipc_endpoint_give_place_on(&g_senders[1].thread);
    ask(2U, 1U, 0U); /* nobody waits, so the place is free for everybody */
    assert(sent(2U) && serve() == 2U);
}

static void test_who_waited_too_long_is_left_out(void) {
    begin();
    ask(1U, 9U, 3U);
    ask(2U, 5U, UINT64_MAX);
    g_ticks += 3U;
    g_senders[1].thread.ipc_wakeup_reason = IPC_ERR_WOULD_BLOCK; /* as the scheduler does */
    g_senders[1].thread.state = THREAD_STATE_READY;
    assert(serve() == 0U && woken(2U));
    run(1U);
    assert(g_senders[1].done && g_senders[1].status == IPC_ERR_WOULD_BLOCK);
    run(2U);
    assert(sent(2U) && serve() == 2U);
}

static void test_a_closed_endpoint_keeps_no_place(void) {
    begin();
    ask(1U, 9U, UINT64_MAX);
    ask(2U, 5U, UINT64_MAX);
    assert(serve() == 0U && woken(1U));
    assert(ipc_endpoint_owner_close(&g_table, g_receive_cap) == IPC_OK);
    g_receive_cap = 0U;
    run(1U);
    run(2U);
    assert(g_senders[1].status == IPC_ERR_CLOSED && g_senders[2].status == IPC_ERR_CLOSED);
    assert(g_senders[1].thread.ipc_place == 0U);
}

int main(void) {
    test_urgent_ones_go_first();
    test_the_place_is_kept();
    test_a_more_urgent_one_takes_the_place();
    test_who_lost_the_place_finds_it_free();
    test_who_gives_up_lets_the_next_one_go();
    test_who_ends_lets_the_next_one_go();
    test_who_waited_too_long_is_left_out();
    test_a_closed_endpoint_keeps_no_place();
    puts("ipc urgent requests: OK");
    return 0;
}
