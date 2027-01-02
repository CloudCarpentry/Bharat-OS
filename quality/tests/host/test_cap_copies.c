/* System calls that use the capabilities of a program away from its home CPU. The
 * capability, message and endpoint code is the real one. The CPUs run in turns: while one
 * waits, the others serve their messages. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../../core/kernel/src/cap/cap_internal.h"
#include "ipc/mk_proto.h"
#include "ipc_endpoint.h"
#include "sched/sched.h"
#include "time/ktime.h"

#define HOME 0U
#define AWAY 1U
#define OTHER 2U
#define CPUS 3U
#define MS 1000000ULL
#define BOTH_ENDS (CAP_RIGHT_ENDPOINT_SEND | CAP_RIGHT_DELEGATE)

uint32_t g_active_core_count = CPUS;
cpu_local_t g_cpu_locals[MAX_CPUS];
bool g_pmm_initialized;

static uint32_t g_cpu;
static uint64_t g_now;
static uint64_t g_ticks[CPUS];
static bool g_stopped[CPUS];
static bool g_no_memory;
static bool g_home_is_gone;
static bool g_no_program;              /* a thread of the kernel has no home to go to */
static void (*g_on_the_way)(void);     /* runs once, before the thread is home */
static uint32_t g_trips_home;
static uint32_t g_waits;               /* polls for an answer from another CPU */
static void (*g_while_waiting)(void);  /* runs once at the next of them */
static void (*g_while_blocked)(void);  /* runs while the thread is blocked */
static bh_thread_t g_thread;

void *kmalloc(size_t size) { return g_no_memory ? NULL : malloc(size); }
void kfree(void *memory) { free(memory); }
hal_irq_state_t hal_irq_save_disable(void) { return 0U; }
void hal_irq_restore(hal_irq_state_t state) { (void)state; }
uint32_t hal_cpu_get_id(void) { return g_cpu; }
uint64_t hal_timer_monotonic_ticks(void) { return g_now / MS; }
bh_ktime_t bh_ktime_now(void) { return g_now; }
bh_kdeadline_t bh_deadline_after_ns(uint64_t duration) { return g_now + duration; }
bool bh_deadline_expired(bh_kdeadline_t deadline) { return g_now >= deadline; }
bool sched_cpu_is_silent(uint32_t cpu) { (void)cpu; return false; }
uint64_t sched_get_ticks(void) { return g_ticks[g_cpu]; }
bh_thread_t *sched_current_thread(void) { return &g_thread; }
void kernel_panic(const char *message) { puts(message); abort(); }
void console_log(int level, const char *format, ...) { (void)level; (void)format; }
int mk_dispatch_legacy_adapter(const bh_mk_wire_message_t *message) { (void)message; return -1; }

static uint32_t g_waits_through[8]; /* copies that threads wait through */
void thread_wait_end_through(const void *table, uint32_t cap_id) { (void)table; (void)cap_id; }
bool thread_waits_through(const void *table, uint32_t cap_id) {
    (void)table;
    for (uint32_t i = 0U; i < 8U; ++i) {
        if (cap_id != 0U && g_waits_through[i] == cap_id) return true;
    }
    return false;
}

static void serve(uint32_t cpu) {
    uint32_t saved = g_cpu;
    g_cpu = cpu;
    assert(bh_mk_drain_local(8U) == K_OK);
    g_cpu = saved;
}

void arch_cpu_relax(void) {
    g_now += MS;
    g_waits++;
    void (*callback)(void) = g_while_waiting;
    g_while_waiting = NULL;
    if (callback != NULL) callback();
    for (uint32_t cpu = 0U; cpu < CPUS; ++cpu) {
        if (cpu != g_cpu && !g_stopped[cpu]) serve(cpu);
    }
}

kstatus_t sched_begin_kernel_work(void) {
    if (g_cpu == HOME) return K_OK;
    if (g_home_is_gone) return K_ERR_DEV_OFFLINE;
    if (g_no_program) return K_OK;
    g_trips_home++;
    g_cpu = HOME;
    void (*callback)(void) = g_on_the_way;
    g_on_the_way = NULL;
    if (callback != NULL) callback();
    return K_OK;
}

void sched_wait_queue_init(wait_queue_t *queue) { memset(queue, 0, sizeof(*queue)); }
void sched_wait_queue_enqueue(wait_queue_t *queue, bh_thread_t *thread) {
    assert(queue->head == NULL);
    queue->head = queue->tail = thread;
}
bh_thread_t *sched_wait_queue_dequeue(wait_queue_t *queue) {
    bh_thread_t *thread = queue->head;
    queue->head = queue->tail = NULL;
    return thread;
}
void sched_wakeup(bh_thread_t *thread) { thread->state = THREAD_STATE_READY; }

/* Something has to wake the thread, or its time has to be up. */
void sched_block(void) {
    assert(g_thread.state == THREAD_STATE_BLOCKED);
    void (*callback)(void) = g_while_blocked;
    g_while_blocked = NULL;
    if (callback != NULL) callback();
    if (g_thread.state == THREAD_STATE_BLOCKED) {
        assert(g_thread.ipc_deadline_ticks != 0U);
        g_ticks[g_cpu] = g_thread.ipc_deadline_ticks;
        g_thread.ipc_wakeup_reason = IPC_ERR_TIMEOUT;
        g_thread.state = THREAD_STATE_READY;
    }
}

/* --- The program: two endpoints, whose capabilities its home CPU owns --- */

static capability_table_t *g_program;
static uint32_t g_send, g_receive;             /* one endpoint */
static uint32_t g_reply_send, g_reply_receive; /* another one */
static capability_table_t *g_copies;           /* of the CPU away */

static uint32_t entries(const capability_table_t *table) {
    uint32_t count = 0U;
    for (uint32_t slot = 0U; slot < cap_table_slots(table); ++slot) {
        count += cap_table_entry(table, slot)->in_use;
    }
    return count;
}

static void start(void) {
    memset(g_stopped, 0, sizeof(g_stopped));
    g_no_memory = g_home_is_gone = false;
    g_cpu = HOME;
    g_program = cap_table_create();
    assert(g_program != NULL);
    assert(ipc_endpoint_create(g_program, &g_send, &g_receive) == IPC_OK);
    assert(ipc_endpoint_create(g_program, &g_reply_send, &g_reply_receive) == IPC_OK);
    g_trips_home = 0U;
    g_cpu = AWAY;
}

/* Ending the program takes all its copies, wherever they are. */
static void end(void) {
    g_cpu = HOME;
    assert(cap_table_destroy(g_program) == K_OK);
    assert(ipc_endpoint_active_count_for_core(HOME) == 0U);
    assert(g_copies == NULL || entries(g_copies) == 0U);
}

/* Uses a capability as a system call on this CPU does. */
static int use(uint32_t cap, cap_rights_mask_t rights, capability_entry_t *entry) {
    capability_table_t *table = g_program;
    assert(cap_use_here(&table, &cap) == K_OK);
    if (g_cpu == AWAY) {
        assert(table != g_program && table->owner_core == AWAY && cap_table_has_copies(table));
        g_copies = table;
    } else {
        assert(table == g_program);
    }
    return cap_table_lookup(table, cap, CAP_TYPE_ENDPOINT, rights, entry);
}

static void revoke_at_home(uint32_t cap) {
    uint32_t saved = g_cpu;
    g_cpu = HOME;
    assert(cap_table_revoke(g_program, cap) == 0);
    g_cpu = saved;
}

static void test_copy_is_kept(void) {
    start();
    capability_entry_t entry;
    assert(use(g_send, CAP_RIGHT_ENDPOINT_SEND, &entry) == 0);
    assert(g_waits != 0U && entry.rights == BOTH_ENDS && entry.parent.owner_core == HOME);
    const uint32_t copy = entry.id;
    g_waits = 0U;
    assert(use(g_send, CAP_RIGHT_ENDPOINT_SEND, &entry) == 0 && entry.id == copy);
    /* A copy allows what the original does, and no more */
    assert(use(g_send, CAP_RIGHT_ENDPOINT_RECEIVE, NULL) == -3);
    assert(g_waits == 0U && g_trips_home == 0U && entries(g_copies) == 1U);

    /* At home there is nothing to copy */
    g_cpu = HOME;
    assert(use(g_send, CAP_RIGHT_ENDPOINT_SEND, NULL) == 0 && entries(g_copies) == 1U);
    end();
}

/* What was never handed on may be copied all the same: nobody else gets it. */
static void test_right_to_delegate_is_not_needed(void) {
    start();
    capability_entry_t entry;
    uint32_t plain;
    g_cpu = HOME;
    assert(cap_table_lookup(g_program, g_send, CAP_TYPE_ENDPOINT, 0U, &entry) == 0);
    assert(cap_table_grant(g_program, CAP_TYPE_ENDPOINT, entry.object_ref,
                           CAP_RIGHT_ENDPOINT_SEND, &plain) == 0);
    g_cpu = AWAY;
    assert(use(plain, CAP_RIGHT_ENDPOINT_SEND, &entry) == 0 && g_trips_home == 0U);
    assert(entry.rights == CAP_RIGHT_ENDPOINT_SEND);

    const uint32_t word = 1U;
    ipc_provenance_t call = {.reply_cap_to_send = plain};
    assert(ipc_endpoint_send_ex(g_program, g_send, &word, sizeof(word), 0U, 0U, 0U, &call) ==
           IPC_ERR_CAP_TRANSFER_NOT_ALLOWED);
    /* Another CPU can still not take a child of its own */
    bh_cap_locator_t locator = entry.parent;
    uint32_t taken;
    assert(cap_remote_fetch(&locator, g_copies, CAP_RIGHT_ENDPOINT_SEND, &taken) ==
           K_ERR_CAP_DENIED);
    end();
}

static void test_revoke_ends_copies_everywhere(void) {
    start();
    assert(use(g_send, CAP_RIGHT_ENDPOINT_SEND, NULL) == 0);
    capability_table_t *other = g_program;
    uint32_t cap = g_send;
    g_cpu = OTHER;
    assert(cap_use_here(&other, &cap) == K_OK && other->owner_core == OTHER);
    assert(cap_table_lookup(other, cap, CAP_TYPE_ENDPOINT, CAP_RIGHT_ENDPOINT_SEND, NULL) == 0);

    revoke_at_home(g_send);
    assert(entries(other) == 0U && entries(g_copies) == 0U);
    g_cpu = AWAY;
    assert(use(g_send, CAP_RIGHT_ENDPOINT_SEND, NULL) != 0);
    assert(g_cpu == HOME && g_trips_home == 1U); /* the home CPU had the last word */

    /* Its slot serves another capability now, of which there may be a copy too */
    capability_entry_t entry;
    uint32_t next = 0U;
    assert(cap_table_lookup(g_program, g_receive, CAP_TYPE_ENDPOINT, 0U, &entry) == 0);
    while (bh_cap_index(next) != bh_cap_index(g_send)) {
        assert(cap_table_grant(g_program, CAP_TYPE_ENDPOINT, entry.object_ref,
                               CAP_RIGHT_ENDPOINT_SEND, &next) == 0);
    }
    g_cpu = AWAY;
    assert(use(next, CAP_RIGHT_ENDPOINT_SEND, NULL) == 0);
    assert(use(g_send, CAP_RIGHT_ENDPOINT_SEND, NULL) != 0 && g_cpu == HOME);
    end();
}

/* The home CPU knows more of the generation of a slot than the handle that a copy is asked for with */
static void test_often_used_slot_has_copies(void) {
    start();
    capability_entry_t endpoint;
    uint32_t cap;
    g_cpu = HOME;
    assert(cap_table_lookup(g_program, g_send, CAP_TYPE_ENDPOINT, 0U, &endpoint) == 0);
    for (uint32_t slot = 0U; slot < cap_table_slots(g_program); ++slot) {
        capability_entry_t *entry = cap_table_entry(g_program, slot);
        if (entry->in_use == 0U) entry->generation = 0x2FFFEU;
    }
    for (uint32_t i = 0U; i < 2U * cap_table_slots(g_program); ++i) {
        g_cpu = HOME;
        assert(cap_table_grant(g_program, CAP_TYPE_ENDPOINT, endpoint.object_ref,
                               CAP_RIGHT_ENDPOINT_SEND, &cap) == 0);
        g_cpu = AWAY;
        assert(use(cap, CAP_RIGHT_ENDPOINT_SEND, NULL) == 0 && g_cpu == AWAY);
        revoke_at_home(cap);
        assert(use(cap, CAP_RIGHT_ENDPOINT_SEND, NULL) != 0);
    }
    end();
}

/* All programs that run on a CPU have their copies in one table there. A program that goes on
 * to use a capability which it no longer has must not get the copy of another program, even if
 * that one has the same number by now. */
static void test_copy_of_another_program(void) {
    start();
    capability_entry_t entry;
    assert(use(g_send, CAP_RIGHT_ENDPOINT_SEND, &entry) == 0);
    const uint32_t slot = entry.id - 1U;
    const uint32_t number = entry.generation & BH_CAP_HANDLE_GEN_MASK;
    revoke_at_home(g_send);
    /* The slot is used almost as often as a number can count */
    cap_table_entry(g_copies, slot)->generation = entry.generation + BH_CAP_HANDLE_GEN_MASK;

    g_cpu = HOME;
    capability_table_t *other = cap_table_create();
    uint32_t send, receive, tries = 0U;
    assert(other != NULL && ipc_endpoint_create(other, &send, &receive) == IPC_OK);
    const uint32_t place = g_program->cspace_id * 5U + bh_cap_index(g_send); /* of the old note */
    for (bool same = false; !same; ++tries) {
        uint32_t cap = 0U;
        assert(tries < 400U);
        g_cpu = HOME;
        assert(cap_table_delegate(other, other, send, CAP_RIGHT_ENDPOINT_SEND, &cap) == 0);
        if ((other->cspace_id * 5U + bh_cap_index(cap) - place) % 16U == 0U) {
            assert(cap_table_revoke(other, cap) == 0); /* it would replace the note */
            continue;
        }
        capability_table_t *table = other;
        uint32_t copy = cap;
        g_cpu = AWAY;
        assert(cap_use_here(&table, &copy) == K_OK && table == g_copies);
        same = bh_cap_index(copy) == slot + 1U && bh_cap_generation(copy) == number;
        if (!same) {
            g_cpu = HOME;
            assert(cap_table_revoke(other, cap) == 0);
        }
    }
    g_cpu = AWAY;
    assert(use(g_send, CAP_RIGHT_NONE, NULL) != 0 && g_cpu == HOME);

    g_cpu = HOME;
    assert(cap_table_destroy(other) == K_OK);
    end();
}

/* What the waits of threads use: a program's capability to itself, and to memory */
static void test_capability_to_wait_has_copies(cap_type_t type, cap_rights_mask_t right) {
    start();
    uint32_t self;
    capability_entry_t entry;
    g_cpu = HOME;
    assert(cap_table_grant(g_program, type, 0x1000U, right, &self) == 0);
    for (uint32_t i = 0U; i < 2U; ++i) {
        g_cpu = AWAY;
        capability_table_t *table = g_program;
        uint32_t cap = self;
        assert(cap_use_here(&table, &cap) == K_OK);
        if (i == 0U) {
            assert(g_cpu == AWAY && g_trips_home == 0U);
            assert(cap_table_lookup(table, cap, type, right, &entry) == 0 &&
                   entry.object_ref == 0x1000U && entry.rights == right);
            revoke_at_home(self);
        } else {
            assert(g_cpu == HOME && cap_table_lookup(table, cap, type, 0U, NULL) != 0);
        }
    }
    end();
}

static void revoke_after_the_answer(void) {
    serve(HOME); /* the copy is on its way */
    revoke_at_home(g_send);
}

static void test_revoke_overtakes_no_copy(void) {
    start();
    g_while_waiting = revoke_after_the_answer;
    assert(use(g_send, CAP_RIGHT_ENDPOINT_SEND, NULL) != 0);
    assert(g_while_waiting == NULL && (g_copies == NULL || entries(g_copies) == 0U));
    end();
}

static void test_room_for_copies_is_limited(void) {
    start();
    enum { MANY = 100 };
    static uint32_t caps[MANY];
    capability_entry_t entry;
    g_cpu = HOME;
    assert(cap_table_lookup(g_program, g_send, CAP_TYPE_ENDPOINT, 0U, &entry) == 0);
    for (uint32_t i = 0U; i < MANY; ++i) {
        assert(cap_table_grant(g_program, CAP_TYPE_ENDPOINT, entry.object_ref, BOTH_ENDS,
                               &caps[i]) == 0);
    }
    g_cpu = AWAY;
    for (uint32_t round = 0U; round < 3U; ++round) {
        for (uint32_t i = 0U; i < MANY; ++i) {
            assert(use(caps[i], CAP_RIGHT_ENDPOINT_SEND, &entry) == 0 && g_cpu == AWAY);
            assert(entry.parent.slot + 1U == bh_cap_index(caps[i]));
        }
    }
    assert(entries(g_copies) == 64U);
    /* Those whose copy had to make room are as easy to take back as the others */
    for (uint32_t i = 0U; i < MANY; i += 2U) revoke_at_home(caps[i]);
    for (uint32_t i = 0U; i < MANY; ++i) {
        g_cpu = AWAY;
        assert((use(caps[i], CAP_RIGHT_ENDPOINT_SEND, NULL) == 0) == (i % 2U != 0U));
    }
    end();
}

/* A copy that a thread waits through does not make room, or threads would wake each other */
static void test_copies_in_use_stay(void) {
    start();
    enum { SETS = 16, WAYS = 4 };
    uint32_t caps[SETS * (WAYS + 1)];
    capability_entry_t entry;
    g_cpu = HOME;
    assert(cap_table_lookup(g_program, g_send, CAP_TYPE_ENDPOINT, 0U, &entry) == 0);
    for (uint32_t i = 0U; i < SETS * (WAYS + 1U); ++i) {
        assert(cap_table_grant(g_program, CAP_TYPE_ENDPOINT, entry.object_ref, BOTH_ENDS,
                               &caps[i]) == 0);
    }
    for (uint32_t i = 0U; i <= WAYS; ++i) {
        capability_table_t *table = g_program;
        uint32_t cap = caps[i * SETS]; /* all in one set */
        g_cpu = AWAY;
        assert(cap_use_here(&table, &cap) == K_OK);
        assert(g_cpu == (i < WAYS ? AWAY : HOME));
        if (i < WAYS) g_waits_through[i] = cap;
    }
    /* One of the threads is done. Its copy makes room, and the others stay. */
    g_waits_through[2] = 0U;
    g_cpu = AWAY;
    assert(use(caps[WAYS * SETS], CAP_RIGHT_ENDPOINT_SEND, NULL) == 0 && g_cpu == AWAY);
    for (uint32_t i = 0U; i < WAYS; ++i) {
        assert((cap_table_lookup(g_copies, g_waits_through[i], CAP_TYPE_ENDPOINT, 0U, NULL) == 0) ==
               (i != 2U));
    }
    memset(g_waits_through, 0, sizeof(g_waits_through));
    end();
}

static void test_what_has_no_copy_goes_home(void) {
    start();
    uint32_t bootstrap;
    g_cpu = HOME;
    assert(cap_table_grant(g_program, CAP_TYPE_BOOTSTRAP, 0x1000U,
                           CAP_RIGHT_BOOTSTRAP_LAUNCH | CAP_RIGHT_DELEGATE, &bootstrap) == 0);
    const uint32_t bad[] = {bootstrap, 0U, g_send + (1U << BH_CAP_GEN_SHIFT), bh_cap_index(g_send),
                            0xFFFFFFFFU, (1U << BH_CAP_GEN_SHIFT)};
    for (uint32_t i = 0U; i < BHARAT_ARRAY_SIZE(bad); ++i) {
        g_cpu = AWAY;
        assert(use(bad[i], CAP_RIGHT_NONE, NULL) != 0 && g_cpu == HOME);
    }
    assert(entries(g_copies) == 0U);

    /* A home CPU that does not answer in time, and the answer that comes too late */
    g_cpu = AWAY;
    g_stopped[HOME] = true;
    assert(use(g_send, CAP_RIGHT_ENDPOINT_SEND, NULL) == 0 && g_cpu == HOME);
    g_stopped[HOME] = false;
    serve(HOME);
    serve(AWAY);
    assert(entries(g_copies) == 0U);

    /* A thread that is no program's stays here, and must not use the CSpace from here */
    g_cpu = AWAY;
    g_no_program = true;
    capability_table_t *table = g_program;
    uint32_t cap = bootstrap;
    assert(cap_use_here(&table, &cap) == K_ERR_CAP_OWNERSHIP);
    g_no_program = false;

    /* And a home CPU that cannot be reached at all */
    g_stopped[HOME] = g_home_is_gone = true;
    cap = g_send;
    assert(cap_use_here(&table, &cap) == K_ERR_DEV_OFFLINE);
    const uint32_t word = 1U;
    assert(ipc_endpoint_send(g_program, g_send, &word, sizeof(word), 0U, 0U, 0U) == IPC_ERR_PERM);
    g_stopped[HOME] = false;
    serve(HOME);
    serve(AWAY);
    end();
}

/* --- Messages --- */

static uint32_t g_word;
static uint32_t g_length;
static bh_ipc_receive_envelope_v1_t g_envelope;

static int receive(uint32_t cap, uint64_t timeout) {
    g_word = 0U;
    return ipc_endpoint_receive_envelope(g_program, cap, &g_word, sizeof(g_word), &g_length,
                                         timeout, &g_envelope);
}

static int send(uint32_t cap, uint32_t word, uint32_t cap_to_send, uint32_t reply_cap) {
    ipc_provenance_t call = {.reply_cap_to_send = reply_cap, .has_provenance = 1U};
    return ipc_endpoint_send_ex(g_program, cap, &word, sizeof(word), 0U, cap_to_send,
                                cap_to_send != 0U ? CAP_RIGHT_ENDPOINT_SEND : 0U, &call);
}

static void send_from_home(void) {
    uint32_t saved = g_cpu;
    g_cpu = HOME;
    assert(send(g_send, 7U, 0U, 0U) == IPC_OK);
    g_cpu = saved;
}

static void send_reply_cap_from_home(void) {
    uint32_t saved = g_cpu;
    g_cpu = HOME;
    assert(send(g_send, 8U, 0U, g_reply_send) == IPC_OK);
    g_cpu = saved;
}

static void test_messages_away_from_home(void) {
    start();
    assert(send(g_send, 5U, 0U, 0U) == IPC_OK && send(g_send, 6U, 0U, 0U) == IPC_ERR_WOULD_BLOCK);
    assert(receive(g_receive, 0U) == IPC_OK && g_word == 5U && g_length == sizeof(g_word));
    assert(receive(g_receive, 0U) == IPC_ERR_WOULD_BLOCK);
    assert(send(g_receive, 5U, 0U, 0U) == IPC_ERR_PERM && receive(g_send, 0U) == IPC_ERR_PERM);
    g_while_blocked = send_from_home;
    assert(receive(g_receive, UINT64_MAX) == IPC_OK && g_word == 7U && g_while_blocked == NULL);
    assert(receive(g_receive, 10U) == IPC_ERR_TIMEOUT);
    assert(g_trips_home == 0U);
    end();
}

/* Only the home CPU can add a capability to the program's CSpace. */
static void test_message_with_a_capability(void) {
    start();
    assert(send(g_send, 5U, 0U, g_reply_send) == IPC_OK && g_trips_home == 0U);
    /* The message names the program's own capability, so the copy may go */
    assert(use(g_reply_send, CAP_RIGHT_ENDPOINT_SEND, NULL) == 0);
    for (uint32_t slot = 0U; slot < cap_table_slots(g_copies); ++slot) {
        const capability_entry_t *entry = cap_table_entry(g_copies, slot);
        if (entry->in_use != 0U) {
            assert(cap_table_revoke(g_copies, entry->id | (entry->generation << 16)) == 0);
        }
    }
    assert(receive(g_receive, 0U) == IPC_OK && g_word == 5U);
    assert(g_cpu == HOME && g_trips_home == 1U);
    uint32_t reply = g_envelope.reply_send_cap;
    assert(cap_table_lookup(g_program, reply, CAP_TYPE_ENDPOINT, CAP_RIGHT_ENDPOINT_SEND, NULL) ==
           0);

    /* Any other capability is sent from home */
    g_cpu = AWAY;
    assert(send(reply, 9U, g_send, 0U) == IPC_OK && g_cpu == HOME && g_trips_home == 2U);
    assert(receive(g_reply_receive, 0U) == IPC_OK && g_word == 9U);

    /* The message comes during a wait, and the clocks of the two CPUs differ */
    g_cpu = AWAY;
    g_ticks[HOME] = 1000U;
    g_ticks[AWAY] = 5000U;
    g_while_blocked = send_reply_cap_from_home;
    assert(receive(g_receive, 20U) == IPC_OK && g_word == 8U && g_cpu == HOME);
    g_cpu = AWAY;

    /* No home, no message: it stays for later */
    send_reply_cap_from_home();
    assert(use(g_receive, CAP_RIGHT_ENDPOINT_RECEIVE, NULL) == 0);
    g_home_is_gone = true;
    assert(receive(g_receive, 0U) == IPC_ERR_CAP_INSTALL_FAILED);
    g_home_is_gone = false;
    assert(receive(g_receive, 0U) == IPC_OK && g_word == 8U);
    end();
}

/* The CPU of the sender sends the capabilities along, because it knows who received last.
 * Then the receiver does not have to ask it. */
static void test_capabilities_come_with_the_message(void) {
    start();
    g_cpu = OTHER;
    capability_table_t *service = cap_table_create();
    g_cpu = HOME;
    uint32_t inbox = 0U;
    assert(service != NULL);
    assert(cap_table_delegate(g_program, service, g_receive, CAP_RIGHT_ENDPOINT_RECEIVE |
                              CAP_RIGHT_DELEGATE, &inbox) == 0);
    for (uint32_t round = 0U; round < 4U; ++round) {
        g_cpu = OTHER;
        g_thread.state = THREAD_STATE_READY;
        g_while_blocked = NULL;
        assert(ipc_endpoint_receive_envelope(service, inbox, &g_word, sizeof(g_word), &g_length, 1U,
                                             &g_envelope) == IPC_ERR_TIMEOUT);
        g_cpu = HOME;
        assert(send(g_send, round, g_send, g_reply_send) == IPC_OK);
        if (round == 2U) revoke_at_home(g_reply_send);
        g_cpu = OTHER;
        g_waits = 0U;
        const int status = ipc_endpoint_receive_envelope(service, inbox, &g_word, sizeof(g_word),
                                                         &g_length, 0U, &g_envelope);
        if (round == 2U) {
            assert(status == IPC_ERR_CAP_INSTALL_FAILED && entries(service) == 1U);
            break;
        }
        assert(status == IPC_OK && g_word == round && g_waits == 0U);
        capability_entry_t reply, authority, sent;
        assert(cap_table_lookup(service, g_envelope.reply_send_cap, CAP_TYPE_ENDPOINT,
                                CAP_RIGHT_ENDPOINT_SEND, &reply) == 0);
        assert(cap_table_lookup(service, g_envelope.authority_cap, CAP_TYPE_ENDPOINT,
                                CAP_RIGHT_ENDPOINT_SEND, &authority) == 0);
        assert(cap_table_lookup(g_program, g_send, CAP_TYPE_ENDPOINT, 0U, &sent) == 0 &&
               authority.object_ref == sent.object_ref);
        assert(cap_table_lookup(g_program, g_reply_send, CAP_TYPE_ENDPOINT, 0U, &sent) == 0 &&
               reply.object_ref == sent.object_ref);
        assert(cap_table_revoke(service, g_envelope.reply_send_cap) == 0);
        assert(cap_table_revoke(service, g_envelope.authority_cap) == 0);
    }
    g_cpu = OTHER;
    assert(cap_table_destroy(service) == K_OK);
    end();
}

static void ten_ticks_later(void) {
    g_ticks[AWAY] += 10U;
    send_reply_cap_from_home();
}

static void take_the_message(void) {
    assert(receive(g_receive, 0U) == IPC_OK && g_word == 8U);
}

/* Another thread is faster at home, so the rest of the time is spent waiting there. */
static void test_time_limit_goes_along(void) {
    start();
    g_ticks[HOME] = 9000U;
    g_ticks[AWAY] = 100U;
    assert(use(g_receive, CAP_RIGHT_ENDPOINT_RECEIVE, NULL) == 0);
    g_while_blocked = ten_ticks_later;
    g_on_the_way = take_the_message;
    assert(receive(g_receive, 30U) == IPC_ERR_TIMEOUT);
    assert(g_on_the_way == NULL && g_cpu == HOME && g_ticks[HOME] == 9020U);

    /* A send waits for its copies before it looks at the endpoint, and still ends in time */
    g_ticks[HOME] = 9000U;
    g_ticks[AWAY] = 100U;
    g_cpu = AWAY;
    assert(send(g_send, 1U, 0U, 0U) == IPC_OK);
    const uint32_t word = 2U;
    assert(ipc_endpoint_send(g_program, g_send, &word, sizeof(word), 30U, 0U, 0U) ==
           IPC_ERR_TIMEOUT);
    assert(g_cpu == AWAY && g_ticks[AWAY] == 130U);
    end();
}

static void revoke_send(void) { revoke_at_home(g_send); }
static void revoke_receive(void) { revoke_at_home(g_receive); }

/* The send capability is good, but is taken back while the CPU waits for the other copy. */
static void test_revoke_during_a_send(void) {
    start();
    assert(use(g_send, CAP_RIGHT_ENDPOINT_SEND, NULL) == 0);
    g_while_waiting = revoke_send;
    assert(send(g_send, 5U, 0U, g_reply_send) == IPC_ERR_PERM && g_while_waiting == NULL);
    g_cpu = HOME;
    assert(receive(g_receive, 0U) == IPC_ERR_WOULD_BLOCK);
    end();
}

static void test_revoke_during_a_receive(void) {
    start();
    /* A second capability keeps the endpoint open, so that only the first one ends */
    capability_entry_t entry;
    uint32_t second;
    g_cpu = HOME;
    assert(cap_table_lookup(g_program, g_receive, CAP_TYPE_ENDPOINT, 0U, &entry) == 0);
    assert(cap_table_grant(g_program, CAP_TYPE_ENDPOINT, entry.object_ref,
                           CAP_RIGHT_ENDPOINT_RECEIVE, &second) == 0);
    g_cpu = AWAY;
    g_while_blocked = revoke_receive;
    assert(receive(g_receive, 10U) != IPC_OK);
    g_cpu = AWAY;
    send_from_home();
    assert(receive(g_receive, 10U) == IPC_ERR_PERM && g_cpu == HOME);
    assert(receive(second, 0U) == IPC_OK && g_word == 7U);

    /* The last one closes the endpoint, although a copy held on to it too */
    g_cpu = AWAY;
    assert(use(second, CAP_RIGHT_ENDPOINT_RECEIVE, NULL) == 0);
    revoke_at_home(second);
    assert(send(g_send, 1U, 0U, 0U) == IPC_ERR_CLOSED);
    end();
}

static void test_no_memory_for_copies(void) {
    start();
    g_cpu = OTHER;
    g_no_memory = true;
    /* The first page for copies comes from the reserve of the CPU */
    capability_table_t *table = g_program;
    uint32_t cap = g_send;
    assert(cap_use_here(&table, &cap) == K_OK);
    assert(cap_table_lookup(table, cap, CAP_TYPE_ENDPOINT, CAP_RIGHT_ENDPOINT_SEND, NULL) == 0);
    g_no_memory = false;
    end();
}

int main(void) {
    assert(bh_mk_fabric_init(CPUS) == K_OK);
    for (g_cpu = 0U; g_cpu < CPUS; ++g_cpu) assert(cap_remote_cpu_online() == K_OK);

    test_no_memory_for_copies();
    test_copy_is_kept();
    test_right_to_delegate_is_not_needed();
    test_revoke_ends_copies_everywhere();
    test_revoke_overtakes_no_copy();
    test_often_used_slot_has_copies();
    test_copy_of_another_program();
    test_capability_to_wait_has_copies(CAP_TYPE_PROCESS, CAP_RIGHT_RESOURCE_ALLOC);
    test_capability_to_wait_has_copies(CAP_TYPE_MEMORY, CAP_RIGHT_MEMORY_MAP);
    test_room_for_copies_is_limited();
    test_copies_in_use_stay();
    test_what_has_no_copy_goes_home();
    test_messages_away_from_home();
    test_message_with_a_capability();
    test_capabilities_come_with_the_message();
    test_time_limit_goes_along();
    test_revoke_during_a_send();
    test_revoke_during_a_receive();
    puts("PASS: capability copies away from the home CPU");
    return 0;
}
