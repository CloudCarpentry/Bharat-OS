/* Capabilities under load, for ADR-056: one slot is used more often than a handle can count, and
 * then millions of random operations run on four CPUs, where CPUs stop answering and entries are
 * in use during a revoke. The capability and message code is the real one. The CPUs run in turns:
 * while one waits, the others serve their messages. So this finds wrong states, but no races
 * between two instructions: cap_smp_check.c and the QEMU targets look for those.
 *
 * test_cap_stress [operations [seed]] */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../../core/kernel/src/cap/cap_internal.h"
#include "ipc/mk_proto.h"
#include "sched/sched.h"
#include "time/ktime.h"

#define CPUS 4U
#define MS 1000000ULL
#define RIGHTS (CAP_RIGHT_DELEGATE | CAP_RIGHT_MEMORY_MAP)
#define DEFAULT_OPERATIONS 2000000U

uint32_t g_active_core_count = CPUS;
cpu_local_t g_cpu_locals[MAX_CPUS];
bool g_pmm_initialized;

static uint32_t g_cpu;
static uint64_t g_now;
static bool g_stopped[CPUS];
static uint64_t g_memory; /* allocations that were not given back */

void *kmalloc(size_t size) { g_memory++; return malloc(size); }
void kfree(void *memory) { g_memory -= memory != NULL; free(memory); }
hal_irq_state_t hal_irq_save_disable(void) { return 0U; }
void hal_irq_restore(hal_irq_state_t state) { (void)state; }
uint32_t hal_cpu_get_id(void) { return g_cpu; }
uint64_t hal_timer_monotonic_ticks(void) { return g_now / MS; }
bh_ktime_t bh_ktime_now(void) { return g_now; }
bh_kdeadline_t bh_deadline_after_ns(uint64_t duration) { return g_now + duration; }
bool bh_deadline_expired(bh_kdeadline_t deadline) { return (g_now += MS / 10U) >= deadline; } /* looking takes time */
bool sched_cpu_is_silent(uint32_t cpu) { (void)cpu; return false; }
void kernel_panic(const char *message) { puts(message); abort(); }
void console_log(int level, const char *format, ...) { (void)level; (void)format; }
int mk_dispatch_legacy_adapter(const bh_mk_wire_message_t *message) { (void)message; return -1; }
void thread_wait_end_through(const void *table, uint32_t cap_id) { (void)table; (void)cap_id; }
bool thread_waits_through(const void *table, uint32_t cap_id) { (void)table; (void)cap_id; return false; }

static void serve(uint32_t cpu) {
    const uint32_t saved = g_cpu;
    g_cpu = cpu;
    assert(bh_mk_drain_local(8U) == K_OK);
    g_cpu = saved;
}

static void serve_all(void) {
    for (uint32_t cpu = 0U; cpu < CPUS; ++cpu) {
        if (cpu != g_cpu && !g_stopped[cpu]) serve(cpu);
    }
}

void arch_cpu_relax(void) {
    g_now += MS;
    serve_all();
}

static uint32_t g_home; /* of the program that makes a system call */
kstatus_t sched_begin_kernel_work(void) {
    g_cpu = g_home;
    return K_OK;
}

/* Every root names an object of its own, so an answer for the wrong one is always seen. An object
 * lives as long as a capability to it. */
#define OBJECTS (1U << 23)
static uint8_t g_references[OBJECTS];
static uint32_t g_objects; /* so many were made, and */
static uint32_t g_living;  /* so many still live */

void bh_memory_object_acquire(uint64_t object) {
    assert(object < OBJECTS);
    g_living += g_references[object]++ == 0U;
}
void bh_memory_object_release(uint64_t object) {
    assert(object < OBJECTS && g_references[object] != 0U);
    g_living -= --g_references[object] == 0U;
}

static capability_table_t *g_tables[CPUS]; /* one program for each CPU, which is its home */

static uint32_t entries(const capability_table_t *table) {
    uint32_t count = 0U;
    for (uint32_t i = 0U; i < cap_table_slots(table); ++i) count += cap_table_entry(table, i)->in_use;
    return count;
}

/* The object that a program reaches with this handle in a system call on this CPU, or 0 */
static uint32_t reach(uint32_t program, uint32_t cap, uint32_t cpu) {
    capability_table_t *table = g_tables[program];
    capability_entry_t entry;
    g_home = program;
    g_cpu = cpu;
    if (cap_use_here(&table, &cap) != K_OK ||
        cap_table_lookup(table, cap, CAP_TYPE_MEMORY, CAP_RIGHT_MEMORY_MAP, &entry) != 0) return 0U;
    return (uint32_t)entry.object_ref;
}

static uint32_t grant(uint32_t program, uint32_t *cap) {
    g_cpu = program;
    assert(++g_objects < OBJECTS);
    assert(cap_table_grant(g_tables[program], CAP_TYPE_MEMORY, g_objects, RIGHTS, cap) == 0);
    return g_objects;
}

static void revoke(uint32_t program, uint32_t cap) {
    g_cpu = program;
    assert(cap_table_revoke(g_tables[program], cap) == 0);
}

/* --- One slot --- */

#define PERIOD 65535U

static void start(void) {
    for (g_cpu = 0U; g_cpu < CPUS; ++g_cpu) assert((g_tables[g_cpu] = cap_table_create()) != NULL);
}

static void end(void) {
    for (g_cpu = 0U; g_cpu < CPUS; ++g_cpu) assert(cap_table_destroy(g_tables[g_cpu]) == K_OK);
    assert(g_living == 0U);
}

/* Each program has one free slot, and a capability goes from the first to the second one. A handle
 * names nothing after its slot was given up, until it comes back after PERIOD uses. That is the
 * limit of 16 bits. What the kernel keeps itself counts further, and must never come back. */
static void test_one_slot(void) {
    start();
    uint32_t kept = 0U;
    for (uint32_t program = 0U; program < 2U; ++program) {
        while (entries(g_tables[program]) < BH_CAP_FIRST_SLOTS - 1U) (void)grant(program, &kept);
    }
    uint32_t first[2] = {0U}, last[2] = {0U}, back = 0U;
    bh_cap_locator_t message = {0};
    for (uint32_t use = 0U; use < 3U * PERIOD + 10U; ++use) {
        uint32_t cap[2];
        const uint32_t object = grant(0U, &cap[0]);
        assert(cap_table_delegate(g_tables[0], g_tables[1], cap[0], RIGHTS, &cap[1]) == 0);
        if (use == 0U) {
            first[0] = cap[0];
            first[1] = cap[1];
            assert(bh_cap_transfer_capture(g_tables[0], cap[0], RIGHTS, &message) == K_OK);
        } else if (cap[0] == first[0]) {
            uint32_t late; /* a message that was sent at first, for other CPUs */
            ++back;
            for (g_cpu = 2U; g_cpu < CPUS; ++g_cpu)
                assert(bh_cap_transfer_install(&message, g_tables[g_cpu], RIGHTS, &late) != K_OK);
        }
        assert((cap[0] == first[0]) == (use % PERIOD == 0U) && bh_cap_is_valid_encoding(cap[0]));
        assert((cap[1] == first[1]) == (use % PERIOD == 0U) && bh_cap_is_valid_encoding(cap[1]));
        /* On two CPUs, one of which works with a copy */
        for (uint32_t program = 0U; program < 2U; ++program) {
            assert(reach(program, cap[program], use % CPUS) == object);
            assert(use == 0U || reach(program, last[program], use % CPUS) == 0U);
            last[program] = cap[program];
        }
        revoke(0U, cap[0]);
        assert(reach(0U, cap[0], use % CPUS) == 0U && reach(1U, cap[1], use % CPUS) == 0U);
        assert(g_references[object] == 0U);
    }
    assert(back == 3U);
    assert(entries(g_tables[0]) == BH_CAP_FIRST_SLOTS - 1U && entries(g_tables[1]) == entries(g_tables[0]));
    end();
}

/* --- Random operations, compared with a model --- */

#define NODES 128U
#define OLD 1024U
typedef struct {
    uint32_t program, cap, object;
    uint32_t parent; /* + 1, or 0 */
    bool alive;
} node_t;
static node_t g_nodes[NODES];
static uint32_t g_alive;
static uint16_t g_by_slot[CPUS][BH_CAP_MAX_SLOTS + 1U]; /* the node, + 1 */
static struct { uint32_t program, cap; } g_old[OLD];    /* handles that are over */
static uint32_t g_olds;
static uint32_t g_random;
static struct { uint32_t revokes, unfinished, ends, lost, messages, old_uses, came_back; } g_done;

static uint32_t random_below(uint32_t limit) {
    g_random ^= g_random << 13;
    g_random ^= g_random >> 17;
    g_random ^= g_random << 5;
    return g_random % limit;
}

static void add_node(uint32_t program, uint32_t cap, uint32_t object, uint32_t parent) {
    uint32_t i = 0U;
    while (g_nodes[i].alive) ++i;
    g_nodes[i] = (node_t){program, cap, object, parent, true};
    assert(g_by_slot[program][bh_cap_index(cap)] == 0U); /* given out while somebody has it */
    g_by_slot[program][bh_cap_index(cap)] = (uint16_t)(i + 1U);
    ++g_alive;
}

static void end_node(uint32_t i) {
    node_t *node = &g_nodes[i];
    node->alive = false;
    g_by_slot[node->program][bh_cap_index(node->cap)] = 0U;
    g_old[g_olds % OLD].program = node->program;
    g_old[g_olds++ % OLD].cap = node->cap;
    --g_alive;
}

static uint32_t any_node(void) {
    uint32_t i = random_below(NODES);
    while (!g_nodes[i].alive) i = (i + 1U) % NODES;
    return i;
}

static bool is_from(uint32_t i, uint32_t root) {
    while (i != root && g_nodes[i].parent != 0U) i = g_nodes[i].parent - 1U;
    return i == root;
}

/* Only the CPU that passed something on knows where it went. */
static bool can_be_asked(uint32_t i, uint32_t root) {
    for (; !g_stopped[g_nodes[i].program]; i = g_nodes[i].parent - 1U) {
        if (i == root) return true;
    }
    return false;
}

/* After the revoke of root has reported success */
static void end_subtree(uint32_t root) {
    uint32_t below[NODES], count = 0U;
    for (uint32_t i = 0U; i < NODES; ++i) {
        if (g_nodes[i].alive && is_from(i, root)) below[count++] = i;
    }
    for (uint32_t k = 0U; k < count; ++k) {
        const node_t *node = &g_nodes[below[k]];
        assert(reach(node->program, node->cap, random_below(CPUS)) == 0U);
        end_node(below[k]);
    }
}

static void check_all(void) {
    uint32_t in_use[CPUS] = {0U};
    for (uint32_t i = 0U; i < NODES; ++i) {
        const node_t *node = &g_nodes[i];
        if (!node->alive) continue;
        ++in_use[node->program];
        assert(reach(node->program, node->cap, node->program) == node->object);
    }
    for (uint32_t program = 0U; program < CPUS; ++program)
        assert(entries(g_tables[program]) == in_use[program]);
}

/* A revoke that cannot finish: a CPU does not answer, or somebody uses what is revoked. It must say
 * so, and what it was for must end all the same. The program repeats it, or ends. */
static void unfinished_revoke(uint32_t root) {
    const node_t node = g_nodes[root];
    uint32_t used = NODES;
    uint32_t pin = UINT32_MAX;
    const uint32_t other = (node.program + 1U + random_below(CPUS - 1U)) % CPUS;
    bool needed = false; /* the CPU that stops */
    for (uint32_t i = 0U; i < NODES; ++i) {
        if (!g_nodes[i].alive || !is_from(i, root)) continue;
        if (used == NODES || random_below(3U) == 0U) used = i;
        needed |= g_nodes[i].program == other;
    }
    if (random_below(2U) == 0U) {
        const cap_validation_request_t request = {.cap_id = g_nodes[used].cap,
            .expected_object_type = CAP_TYPE_MEMORY, .required_rights = CAP_RIGHT_MEMORY_MAP};
        g_cpu = g_nodes[used].program;
        assert(cap_validate_and_pin(g_tables[g_cpu], &request, NULL, &pin) == K_OK);
    } else {
        g_stopped[other] = true;
    }
    g_cpu = node.program;
    const int status = cap_table_revoke(g_tables[node.program], node.cap);
    assert(pin != UINT32_MAX ? status == K_ERR_TIMEOUT : !needed || status == K_ERR_TIMEOUT);
    if (status != 0) {
        ++g_done.unfinished;
        assert(reach(node.program, node.cap, node.program) == 0U);
        /* Nothing is used again and the object lives, until the revoke is done */
        assert(cap_table_entry(g_tables[node.program], bh_cap_index(node.cap) - 1U)->in_use != 0U);
        assert(g_references[node.object] != 0U);
        for (uint32_t i = 0U; i < NODES; ++i) { /* who can be asked has lost it already */
            if (g_nodes[i].alive && is_from(i, root) && can_be_asked(i, root))
                assert(reach(g_nodes[i].program, g_nodes[i].cap, g_nodes[i].program) == 0U);
        }
    }
    g_stopped[other] = false;
    if (pin != UINT32_MAX) cap_unpin(g_tables[g_nodes[used].program], pin);
    if (status != 0) revoke(node.program, node.cap);
    end_subtree(root);
}

/* A capability that goes to a CPU which does not answer. The sender hears that it failed, so it must
 * not stay there. */
static void lost_share(uint32_t from) {
    const node_t node = g_nodes[from];
    const uint32_t to = (node.program + 1U + random_below(CPUS - 1U)) % CPUS;
    uint32_t cap = 0U;
    g_cpu = node.program;
    g_stopped[to] = true;
    assert(cap_table_delegate(g_tables[node.program], g_tables[to], node.cap, RIGHTS, &cap) ==
           K_ERR_TIMEOUT);
    g_stopped[to] = false;
    for (uint32_t i = 0U; i < 3U; ++i) {
        serve(to);
        serve(node.program);
        g_cpu = node.program;
        cap_remote_retry();
    }
    ++g_done.lost;
}

static void end_program(uint32_t program) {
    for (uint32_t i = 0U; i < NODES; ++i) {
        /* It ends what it lent to other CPUs. Here it has nobody else to lend to, except itself. */
        if (g_nodes[i].alive && g_nodes[i].program == program) {
            g_cpu = program;
            revoke(program, g_nodes[i].cap);
            end_subtree(i);
        }
    }
    g_cpu = program;
    assert(cap_table_destroy(g_tables[program]) == K_OK);
    assert((g_tables[program] = cap_table_create()) != NULL);
    for (uint32_t i = 0U; i < OLD; ++i) { /* a new program starts with no handles to remember */
        if (g_old[i].program == program) g_old[i].cap = 0U;
    }
    ++g_done.ends;
}

static void share(uint32_t from, uint32_t to) {
    const node_t node = g_nodes[from];
    uint32_t cap = 0U;
    g_cpu = node.program;
    if (random_below(2U) == 0U) {
        assert(cap_table_delegate(g_tables[node.program], g_tables[to], node.cap, RIGHTS, &cap) == 0);
    } else {
        bh_cap_locator_t message;
        bh_cap_offer_t offer;
        assert(bh_cap_transfer_capture(g_tables[node.program], node.cap, RIGHTS, &message) == K_OK);
        bh_cap_transfer_offer(&message, RIGHTS, to, &offer);
        const bool too_late = random_below(8U) == 0U; /* the sender takes it back first */
        if (too_late) {
            revoke(node.program, node.cap);
            end_subtree(from);
        }
        g_cpu = to;
        const kstatus_t status = bh_cap_transfer_take(&message, &offer, g_tables[to], RIGHTS, &cap);
        assert((status == K_OK) == !too_late);
        ++g_done.messages;
        if (too_late) return;
    }
    add_node(to, cap, node.object, from + 1U);
}

static uint32_t depth_of(uint32_t i) {
    uint32_t depth = 0U;
    for (; g_nodes[i].parent != 0U; i = g_nodes[i].parent - 1U) ++depth;
    return depth;
}

static void test_random_operations(uint32_t operations, uint32_t seed) {
    start();
    g_random = seed;
    for (uint32_t step = 0U; step < operations; ++step) {
        const uint32_t action = random_below(1000U);
        if (g_alive == 0U || (action < 200U && g_alive < NODES)) {
            const uint32_t program = random_below(CPUS);
            uint32_t cap;
            const uint32_t object = grant(program, &cap);
            add_node(program, cap, object, 0U);
        } else if (action < 450U) {
            const uint32_t from = any_node();
            if (g_alive < NODES && depth_of(from) < BH_CAP_MAX_REMOTE_DEPTH) share(from, random_below(CPUS));
        } else if (action < 650U) {
            const uint32_t i = any_node();
            revoke(g_nodes[i].program, g_nodes[i].cap);
            end_subtree(i);
            ++g_done.revokes;
        } else if (action < 660U) {
            unfinished_revoke(any_node());
        } else if (action < 665U) {
            lost_share(any_node());
        } else if (action < 666U) {
            end_program(random_below(CPUS));
        } else if (action < 850U) {
            const node_t *node = &g_nodes[any_node()];
            assert(reach(node->program, node->cap, random_below(CPUS)) == node->object);
        } else if (g_olds != 0U) { /* a handle that is over, on any CPU */
            const uint32_t i = random_below(g_olds < OLD ? g_olds : OLD);
            const uint32_t program = g_old[i].program, cap = g_old[i].cap;
            const uint32_t object = reach(program, cap, random_below(CPUS));
            const uint32_t now = g_by_slot[program][bh_cap_index(cap)];
            if (now != 0U && g_nodes[now - 1U].cap == cap) { /* the program got the same again */
                assert(object == g_nodes[now - 1U].object);
                ++g_done.came_back;
            } else {
                assert(object == 0U);
            }
            ++g_done.old_uses;
        }
        if (step % 64U == 0U) check_all();
    }
    check_all();
    for (uint32_t program = 0U; program < CPUS; ++program) end_program(program);
    assert(g_alive == 0U);
    end();
}

int main(int argc, char **argv) {
    const uint32_t operations = argc > 1 ? (uint32_t)strtoul(argv[1], NULL, 0) : DEFAULT_OPERATIONS;
    const uint32_t seed = argc > 2 ? (uint32_t)strtoul(argv[2], NULL, 0) : 20270102U;
    assert(bh_mk_fabric_init(CPUS) == K_OK);
    for (g_cpu = 0U; g_cpu < CPUS; ++g_cpu) assert(cap_remote_cpu_online() == K_OK);

    test_one_slot();
    printf("PASS: one slot was used %u times, and its handles came back only after %u uses\n",
           3U * PERIOD + 10U, PERIOD);
    test_random_operations(operations, seed);
    printf("PASS: %u operations, seed %u: %u revokes, %u of them unfinished at first, %u programs "
           "ended, %u messages, %u shares without an answer, %u uses of old handles, %u of them "
           "given out again\n", operations, seed, g_done.revokes + g_done.unfinished,
           g_done.unfinished, g_done.ends, g_done.messages, g_done.lost, g_done.old_uses, g_done.came_back);
    return 0;
}
