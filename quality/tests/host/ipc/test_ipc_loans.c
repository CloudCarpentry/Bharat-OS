/* Which service has the loan of which caller, and when it is over, see ADR-062. The endpoint code is
 * real. The threads are contexts of this process, and the test chooses which one runs. What a loan
 * does is in test_sched_loan.c. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ucontext.h>

#include "capability/cap_access.h"
#include "ipc_endpoint.h"
#include "mm/mem_account.h"
#include "sched/sched.h"

#define STACK 65536U
#define NO_TIMEOUT UINT64_MAX

typedef struct {
    bh_thread_t thread;
    bh_process_t program;
    ucontext_t context;
    char stack[STACK];
    enum { CALL, RECEIVE, ANSWER, RECEIVE_ONLY_BYTES } what;
    uint32_t to, reply, at; /* capabilities */
    uint32_t got;           /* the right to answer */
    int status;
    bool done;
    uint32_t told; /* how often its CPU was told that a loan is over */
} actor_t;

enum { LOW, HIGH, POOR, SERVICE, SECOND, DEEPER, ACTORS };
static actor_t g_actors[ACTORS];
static actor_t *g_current;
static ucontext_t g_test;
static uint64_t g_ends[16]; /* the endpoints. Number i has the capabilities 2i+1 to send and 2i+2 to receive */
static uint32_t g_endpoints;
static capability_table_t g_table;

/* ---- The scheduler ---- */
uint32_t hal_cpu_get_id(void) { return 0U; }
uint64_t sched_get_ticks(void) { return 0U; }
bh_thread_t *sched_current_thread(void) { return g_current ? &g_current->thread : NULL; }
void sched_block(void) {
    actor_t *self = g_current;
    g_current = NULL;
    swapcontext(&self->context, &g_test);
}
static void settle(bh_thread_t *thread) {
    if (thread->offered_loan.number != 0U) {
        thread->loan = thread->offered_loan;
        thread->offered_loan.number = 0U;
    }
    if (thread->loan.number != 0U &&
        !ipc_endpoint_loan_counts(thread->loan.endpoint, thread->loan.number)) thread->loan.number = 0U;
}
void sched_wakeup(bh_thread_t *thread) {
    assert(thread->state == THREAD_STATE_BLOCKED);
    thread->state = THREAD_STATE_READY;
    settle(thread);
}
void sched_loan_begin(const sched_loan_t *loan) {
    g_current->thread.offered_loan.number = 0U;
    g_current->thread.loan = loan ? *loan : (sched_loan_t){0};
}
void sched_loan_over(uint64_t tid) {
    actor_t *actor = &g_actors[tid - 100U];
    assert(actor != g_current);
    actor->told++;
    settle(&actor->thread);
}
bool sched_has_budget(const bh_process_t *program) { return program != &g_actors[POOR].program; }
void sched_wait_queue_init(wait_queue_t *queue) { *queue = (wait_queue_t){0}; }
void sched_wait_queue_enqueue(wait_queue_t *queue, bh_thread_t *thread) {
    thread->next_waiter = NULL;
    if (queue->tail) queue->tail->next_waiter = thread;
    else queue->head = thread;
    queue->tail = thread;
}
bh_thread_t *sched_wait_queue_dequeue(wait_queue_t *queue) {
    while (queue->head && queue->head->state != THREAD_STATE_BLOCKED) queue->head = queue->head->next_waiter;
    bh_thread_t *thread = queue->head;
    if (thread) queue->head = thread->next_waiter;
    if (!queue->head) queue->tail = NULL;
    if (thread) thread->next_waiter = NULL;
    return thread;
}

/* ---- Capabilities ---- */
int cap_table_grant(capability_table_t *table, cap_type_t type, uint64_t object, cap_rights_mask_t rights,
                    uint32_t *out_cap) {
    (void)table; (void)type;
    const bool receives = (rights & CAP_RIGHT_ENDPOINT_RECEIVE) != 0U;
    g_ends[g_endpoints] = object;
    *out_cap = 2U * g_endpoints + (receives ? 2U : 1U);
    return receives ? ipc_endpoint_acquire_recv_cap(object) : ipc_endpoint_acquire_send_cap(object);
}
int cap_table_lookup(const capability_table_t *table, uint32_t cap, cap_type_t type, cap_rights_mask_t rights,
                     capability_entry_t *out) {
    (void)table; (void)type; (void)rights;
    if (cap == 0U) return -1;
    *out = (capability_entry_t){.type = CAP_TYPE_ENDPOINT, .object_ref = g_ends[(cap - 1U) / 2U]};
    return 0;
}
int cap_table_revoke(capability_table_t *table, uint32_t cap) {
    (void)table;
    return ipc_endpoint_release_send_cap(g_ends[(cap - 1U) / 2U]);
}
kstatus_t cap_use_here(capability_table_t **table, uint32_t *cap) { (void)table; (void)cap; return K_OK; }
kstatus_t cap_go_home(const capability_table_t *home) { (void)home; return K_OK; }
kstatus_t bh_cap_transfer_capture(capability_table_t *table, uint32_t cap, cap_rights_mask_t rights,
                                  bh_cap_locator_t *out) {
    (void)table; (void)rights;
    memset(out, 0, sizeof(*out));
    memcpy(out, &cap, sizeof(cap)); /* only bh_cap_transfer_take() below reads it */
    return K_OK;
}
void bh_cap_transfer_offer(const bh_cap_locator_t *from, cap_rights_mask_t rights, uint32_t core,
                           bh_cap_offer_t *out) {
    (void)from; (void)rights; (void)core; (void)out;
}
kstatus_t bh_cap_transfer_take(const bh_cap_locator_t *from, const bh_cap_offer_t *offer,
                               capability_table_t *to, cap_rights_mask_t rights, uint32_t *out) {
    (void)offer; (void)to; (void)rights;
    memcpy(out, from, sizeof(*out));
    return ipc_endpoint_acquire_send_cap(g_ends[(*out - 1U) / 2U]) == IPC_OK ? K_OK : K_ERR_NOT_FOUND;
}
kstatus_t bh_cap_transfer_install(const bh_cap_locator_t *from, capability_table_t *to,
                                  cap_rights_mask_t rights, uint32_t *out) {
    (void)from; (void)to; (void)rights; (void)out;
    abort();
}
void arch_cpu_relax(void) {}
void kfree(void *allocation) { (void)allocation; }

/* ---- The threads ---- */
static int receive(actor_t *self, uint32_t cap) {
    uint32_t message = 0U, length = 0U;
    bh_ipc_receive_envelope_v1_t envelope;
    const int status = ipc_endpoint_receive_envelope(&g_table, cap, &message, sizeof(message), &length,
                                                     NO_TIMEOUT, &envelope);
    self->got = status == IPC_OK ? envelope.reply_send_cap : 0U;
    return status;
}

static int send(uint32_t cap, uint32_t reply) {
    const uint32_t message = 1U;
    const ipc_provenance_t from = {.has_provenance = 1U, .reply_cap_to_send = reply,
                                   .reply_cap_send_rights = CAP_RIGHT_ENDPOINT_SEND};
    return ipc_endpoint_send_ex(&g_table, cap, &message, sizeof(message), NO_TIMEOUT, 0U, 0U, &from);
}

/* As bh_sys_endpoint_call() */
static void live(void) {
    for (;;) {
        actor_t *self = g_current;
        uint32_t length = 0U, message = 0U;
        switch (self->what) {
            case CALL:
                ipc_endpoint_call_begin(&g_table, self->reply, self->at);
                self->status = send(self->to, self->reply);
                if (self->status == IPC_OK) self->status = receive(self, self->at);
                ipc_endpoint_call_end(&self->thread);
                break;
            case RECEIVE: self->status = receive(self, self->at); break;
            case ANSWER: self->status = send(self->to, 0U); break;
            case RECEIVE_ONLY_BYTES:
                self->status = ipc_endpoint_receive(&g_table, self->at, &message, sizeof(message), &length,
                                                    NO_TIMEOUT, NULL);
                break;
        }
        self->done = true;
        g_current = NULL;
        swapcontext(&self->context, &g_test);
    }
}

static void run(uint32_t who) {
    actor_t *actor = &g_actors[who];
    assert(!actor->done && actor->thread.state != THREAD_STATE_BLOCKED);
    actor->thread.state = THREAD_STATE_RUNNING;
    g_current = actor;
    swapcontext(&g_test, &actor->context);
}

static void call(uint32_t who, uint32_t to, uint32_t reply, uint32_t at) {
    g_actors[who].what = CALL;
    g_actors[who].to = to;
    g_actors[who].reply = reply;
    g_actors[who].at = at;
    g_actors[who].done = false;
    run(who);
}
static void receives(uint32_t who, uint32_t at) {
    g_actors[who].what = RECEIVE;
    g_actors[who].at = at;
    g_actors[who].done = false;
    run(who);
}
static void answers(uint32_t who, uint32_t to) {
    g_actors[who].what = ANSWER;
    g_actors[who].to = to;
    g_actors[who].done = false;
    run(who);
    assert(g_actors[who].done && g_actors[who].status == IPC_OK);
}

static bool waits(uint32_t who) { return !g_actors[who].done && g_actors[who].thread.state == THREAD_STATE_BLOCKED; }
static bool woken(uint32_t who) { return !g_actors[who].done && g_actors[who].thread.state == THREAD_STATE_READY; }
static bool got_message(uint32_t who) { return g_actors[who].done && g_actors[who].status == IPC_OK; }
static bool works_for(uint32_t who, uint32_t caller) {
    const sched_loan_t *loan = &g_actors[who].thread.loan;
    return loan->number != 0U && ipc_endpoint_loan_counts(loan->endpoint, loan->number) &&
           loan->program_id == g_actors[caller].program.process_id &&
           loan->priority == g_actors[caller].thread.priority;
}
static bool works_for_nobody(uint32_t who) { return g_actors[who].thread.loan.number == 0U; }

/* The wait of a thread ends without a message, as with a timeout */
static void gives_up(uint32_t who) {
    g_actors[who].thread.ipc_wakeup_reason = IPC_ERR_WOULD_BLOCK;
    g_actors[who].thread.state = THREAD_STATE_READY;
    run(who);
    assert(g_actors[who].done && g_actors[who].status == IPC_ERR_WOULD_BLOCK);
}

static uint32_t new_endpoint(void) {
    uint32_t send_cap = 0U, receive_cap = 0U;
    assert(ipc_endpoint_create(&g_table, &send_cap, &receive_cap) == IPC_OK);
    assert(receive_cap == send_cap + 1U);
    g_endpoints++;
    return send_cap;
}

static uint32_t g_service, g_low, g_high, g_poor; /* the right to send to each endpoint */
static void begin(void) {
    g_current = NULL;
    while (g_endpoints != 0U) {
        const uint64_t endpoint = g_ends[--g_endpoints];
        for (uint32_t i = 0; i < 8U; ++i) {
            (void)ipc_endpoint_release_send_cap(endpoint);
            (void)ipc_endpoint_release_recv_cap(endpoint);
        }
    }
    for (uint32_t i = 0; i < ACTORS; ++i) {
        actor_t *actor = &g_actors[i];
        memset(actor, 0, offsetof(actor_t, stack));
        actor->told = 0U;
        actor->done = false;
        actor->thread.thread_id = 100U + i;
        actor->thread.process = &actor->program;
        actor->thread.priority = actor->thread.base_priority = i == HIGH ? 20U : 10U - i;
        actor->program.process_id = 200U + i;
        getcontext(&actor->context);
        actor->context.uc_stack.ss_sp = actor->stack;
        actor->context.uc_stack.ss_size = STACK;
        makecontext(&actor->context, live, 0);
    }
    g_service = new_endpoint();
    g_low = new_endpoint();
    g_high = new_endpoint();
    g_poor = new_endpoint();
}

/* The service has a request of this caller, who waits for the answer */
static void begin_with_request(uint32_t caller) {
    begin();
    const uint32_t reply = caller == LOW ? g_low : caller == HIGH ? g_high : g_poor;
    receives(SERVICE, g_service + 1U);
    assert(waits(SERVICE));
    call(caller, g_service, reply, reply + 1U);
    assert(waits(caller) && woken(SERVICE));
}

static void test_from_the_request_to_the_answer(void) {
    begin_with_request(HIGH);
    assert(works_for(SERVICE, HIGH)); /* before it runs */
    run(SERVICE);
    assert(got_message(SERVICE) && works_for(SERVICE, HIGH) && g_actors[SERVICE].thread.loan.taken);

    answers(SERVICE, g_actors[SERVICE].got);
    assert(works_for_nobody(SERVICE) && woken(HIGH));
    run(HIGH);
    assert(got_message(HIGH) && g_actors[HIGH].thread.ipc_call == 0U);
    /* no message to another CPU on this way */
    assert(g_actors[SERVICE].told == 0U && g_actors[HIGH].told == 0U);
}

/* Another request came while the service worked on the first one */
static void test_the_next_request(void) {
    begin_with_request(LOW);
    run(SERVICE);
    call(HIGH, g_service, g_high, g_high + 1U);
    assert(works_for(SERVICE, LOW));
    answers(SERVICE, g_actors[SERVICE].got);
    assert(works_for_nobody(SERVICE));
    receives(SERVICE, g_service + 1U);
    assert(got_message(SERVICE) && works_for(SERVICE, HIGH));
}

static void test_who_lends_nothing(void) {
    /* A program without a budget */
    begin_with_request(POOR);
    assert(works_for_nobody(SERVICE));
    run(SERVICE);
    assert(got_message(SERVICE) && works_for_nobody(SERVICE));

    /* One that waits where the answer does not come, or gives no right to answer */
    begin();
    receives(SERVICE, g_service + 1U);
    call(HIGH, g_service, g_high, g_low + 1U);
    assert(works_for_nobody(SERVICE));
    run(SERVICE);
    assert(works_for_nobody(SERVICE));
    begin();
    receives(SERVICE, g_service + 1U);
    call(HIGH, g_service, 0U, g_high + 1U);
    run(SERVICE);
    assert(got_message(SERVICE) && works_for_nobody(SERVICE));

    /* What it has as a loan itself is not its own */
    begin();
    g_actors[HIGH].thread.priority = 23U;
    g_actors[HIGH].thread.raised_by_loan = true;
    receives(SERVICE, g_service + 1U);
    call(HIGH, g_service, g_high, g_high + 1U);
    assert(g_actors[SERVICE].thread.loan.priority == 20U);
}

/* The service puts the answer off */
static void test_service_takes_another_request(void) {
    begin_with_request(HIGH);
    run(SERVICE);
    receives(SERVICE, g_service + 1U);
    assert(waits(SERVICE) && works_for_nobody(SERVICE) && waits(HIGH));
    call(POOR, g_service, g_poor, g_poor + 1U);
    run(SERVICE);
    assert(got_message(SERVICE) && works_for_nobody(SERVICE));

    /* Also at another endpoint, and by a program that lends nothing */
    begin_with_request(HIGH);
    run(SERVICE);
    const uint32_t other = new_endpoint();
    receives(SERVICE, other + 1U);
    assert(works_for(SERVICE, HIGH));
    call(POOR, other, g_poor, g_poor + 1U);
    run(SERVICE);
    assert(got_message(SERVICE) && works_for_nobody(SERVICE));
}

static void test_service_gives_up_the_right_to_answer(void) {
    begin_with_request(HIGH);
    run(SERVICE);
    g_current = &g_actors[SERVICE];
    assert(cap_table_revoke(&g_table, g_actors[SERVICE].got) == 0);
    g_current = NULL;
    assert(works_for_nobody(SERVICE) && waits(HIGH));
}

static void test_caller_gives_up(void) {
    begin_with_request(HIGH);
    run(SERVICE);
    gives_up(HIGH);
    assert(works_for_nobody(SERVICE) && g_actors[SERVICE].told == 1U);

    /* Before the service runs. Its next wait is another one. */
    begin_with_request(HIGH);
    gives_up(HIGH);
    assert(works_for_nobody(SERVICE));
    run(SERVICE);
    assert(got_message(SERVICE) && works_for_nobody(SERVICE));
    call(HIGH, g_service, g_high, g_high + 1U);
    assert(works_for_nobody(SERVICE));
    receives(SERVICE, g_service + 1U);
    assert(works_for(SERVICE, HIGH));

    /* While the request is in the place for it */
    begin();
    call(HIGH, g_service, g_high, g_high + 1U);
    gives_up(HIGH);
    receives(SERVICE, g_service + 1U);
    assert(got_message(SERVICE) && works_for_nobody(SERVICE));
}

static void test_caller_ends(void) {
    begin_with_request(HIGH);
    run(SERVICE);
    ipc_endpoint_call_end(&g_actors[HIGH].thread); /* as thread_destroy() does */
    assert(works_for_nobody(SERVICE) && g_actors[SERVICE].told == 1U);
    ipc_endpoint_call_end(&g_actors[HIGH].thread);
    assert(g_actors[SERVICE].told == 1U);
}

/* Somebody else tells the caller something at the same endpoint */
static void test_caller_gets_another_message(void) {
    begin_with_request(HIGH);
    run(SERVICE);
    answers(SECOND, g_high);
    assert(works_for_nobody(SERVICE) && g_actors[SERVICE].told == 1U && woken(HIGH));

    /* Also if the service did not take the request yet */
    begin();
    call(HIGH, g_service, g_high, g_high + 1U);
    answers(SECOND, g_high);
    receives(SERVICE, g_service + 1U);
    assert(got_message(SERVICE) && works_for_nobody(SERVICE));
}

/* One of two threads is woken, and the other one is faster */
static void test_two_threads_of_a_service(void) {
    begin_with_request(HIGH);
    receives(SECOND, g_service + 1U);
    assert(got_message(SECOND) && works_for(SECOND, HIGH));
    assert(works_for_nobody(SERVICE) && g_actors[SERVICE].told == 1U);
    run(SERVICE);
    assert(waits(SERVICE));
}

static void test_service_that_does_not_get_the_request(void) {
    /* The endpoint of the service was closed before it ran */
    begin_with_request(HIGH);
    assert(ipc_endpoint_release_recv_cap(g_ends[0]) == IPC_OK);
    run(SERVICE);
    assert(g_actors[SERVICE].status == IPC_ERR_CLOSED && works_for_nobody(SERVICE) && waits(HIGH));

    /* It takes no right to answer */
    begin();
    g_actors[SERVICE].what = RECEIVE_ONLY_BYTES;
    g_actors[SERVICE].at = g_service + 1U;
    run(SERVICE);
    call(HIGH, g_service, g_high, g_high + 1U);
    run(SERVICE);
    assert(got_message(SERVICE) && works_for_nobody(SERVICE));
}

/* A service that asks another one goes on with its loan after that */
static void test_service_asks_another_one(void) {
    begin_with_request(HIGH);
    run(SERVICE);
    const uint32_t deeper = new_endpoint(), own = new_endpoint();
    receives(DEEPER, deeper + 1U);
    g_actors[SERVICE].thread.raised_by_loan = true;
    call(SERVICE, deeper, own, own + 1U);
    assert(waits(SERVICE) && works_for(SERVICE, HIGH));
    run(DEEPER);
    answers(DEEPER, g_actors[DEEPER].got);
    assert(works_for_nobody(DEEPER));
    run(SERVICE);
    assert(got_message(SERVICE) && works_for(SERVICE, HIGH));
}

/* The next owner of the slot of an endpoint does not get the loans of the last one */
static void test_endpoint_is_used_again(void) {
    begin_with_request(HIGH);
    run(SERVICE);
    const sched_loan_t loan = g_actors[SERVICE].thread.loan;
    assert(loan.number != 0U);
    begin();
    receives(SERVICE, g_service + 1U);
    call(HIGH, g_service, g_high, g_high + 1U);
    assert(works_for(SERVICE, HIGH) && !ipc_endpoint_loan_counts(loan.endpoint, loan.number));
}

int main(void) {
    test_from_the_request_to_the_answer();
    test_the_next_request();
    test_who_lends_nothing();
    test_service_takes_another_request();
    test_service_gives_up_the_right_to_answer();
    test_caller_gives_up();
    test_caller_ends();
    test_caller_gets_another_message();
    test_two_threads_of_a_service();
    test_service_that_does_not_get_the_request();
    test_service_asks_another_one();
    test_endpoint_is_used_again();
    puts("ipc loans: OK");
    return 0;
}
