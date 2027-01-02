/* A program in the place of another one: the old one goes on if any step fails, and it is gone
 * completely before the new one runs. */
#undef NDEBUG
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

#include "mm/aspace.h"
#include "mm/mem_account.h"
#include "mm/mm_aspace_switch.h"
#include "process/process_replace.h"
#include "process/user_thread.h"
#include "../sched/long_work_stub.h"

#define THREADS 6U
#define NEW_THREAD 5U /* its place */

static bh_thread_t g_threads[THREADS]; /* thread_id 0: none */
static bool g_exists[THREADS];
static uint32_t g_ends_after[THREADS]; /* so many waits after it was asked to */
static uint32_t g_steps_left;          /* until one fails; 0: none does */
static address_space_t g_old, g_new;
static uint32_t g_spaces;
static uint32_t g_space_busy; /* a CPU still uses the old one, for so many looks */
static bool g_released, g_recorded, g_release_fails;
static mem_account_t g_account;
static bh_process_t g_process = {.process_id = 1U, .account = &g_account};
static jmp_buf g_ended;
static void (*g_in_wait)(void);

static bool step_fails(void) { return g_steps_left != 0U && --g_steps_left == 0U; }

/* --- The kernel --- */
bh_thread_t *sched_current_thread(void) { return &g_threads[0]; }
uint32_t hal_cpu_get_id(void) { return 0U; }
hal_irq_state_t hal_irq_save_disable(void) { return 0U; }
void hal_irq_restore(hal_irq_state_t state) { (void)state; }
void sched_finish_kernel_work_first(void) { g_threads[0].visiting = true; }
void sched_leave_kernel_work_and_end(void) { longjmp(g_ended, 1); }
address_space_t *mm_create_address_space(void) {
    if (step_fails()) return NULL;
    ++g_spaces;
    return &g_new;
}
kstatus_t aspace_set_account(address_space_t *space, mem_account_t *account) {
    assert(space == &g_new && account == &g_account);
    return step_fails() ? K_ERR_QUOTA_EXCEEDED : K_OK;
}
int aspace_destroy(address_space_t *space) {
    assert(space == &g_new && !g_exists[NEW_THREAD]);
    --g_spaces;
    return K_OK;
}
kstatus_t bh_user_image_load(bh_process_t *process, address_space_t *space,
                             const bh_user_image_t *image, bh_user_image_result_t *out) {
    assert(process == &g_process && space == &g_new && image->flags == BH_USER_IMAGE_REPLACES);
    assert(process->addr_space == &g_old); /* the program still has its memory */
    assert(g_long_work == 1U); /* more urgent threads may run meanwhile */
    if (step_fails()) return K_ERR_NO_MEMORY;
    *out = (bh_user_image_result_t){.entry_point = 0x100U, .user_stack_top = 0x9000U,
                                    .aspace = space, .brk_start = 0x5000U};
    return K_OK;
}
kstatus_t arch_user_entry_prepare(arch_user_entry_t *out, address_space_t *space, uintptr_t entry,
                                  uintptr_t sp, uintptr_t argument) {
    assert(space == &g_new && entry == 0x100U && sp == 0x9000U && argument == 0U);
    (void)out;
    return step_fails() ? K_ERR_INVALID_ARG : K_OK;
}
bh_thread_t *user_thread_create(bh_process_t *process, const arch_user_entry_t *entry) {
    assert(process == &g_process && entry->user_sp == 0x9000U);
    if (step_fails()) return NULL;
    g_exists[NEW_THREAD] = true;
    return &g_threads[NEW_THREAD];
}
bh_thread_t *sched_find_thread_by_id(uint64_t id) {
    for (uint32_t i = 0; i < THREADS; ++i)
        if (g_exists[i] && g_threads[i].thread_id == id) return &g_threads[i];
    return NULL;
}
kstatus_t thread_destroy(bh_thread_t *thread) {
    assert(thread == &g_threads[NEW_THREAD]);
    g_exists[NEW_THREAD] = false;
    return K_OK;
}
bh_thread_t *process_next_thread(uint64_t id, uint32_t *cursor) {
    assert(id == g_process.process_id);
    while (*cursor < THREADS) if (g_exists[(*cursor)++]) return &g_threads[*cursor - 1U];
    return NULL;
}
kstatus_t process_end_thread(bh_thread_t *thread) {
    assert(thread != &g_threads[0] && thread != &g_threads[NEW_THREAD]);
    if (g_ends_after[thread - g_threads] == 0U) g_exists[thread - g_threads] = false;
    return K_OK;
}
kstatus_t user_thread_exists(const bh_process_t *process, uint64_t id) {
    (void)process;
    return sched_find_thread_by_id(id) ? K_OK : K_ERR_NOT_FOUND;
}
void thread_wait_begin(thread_wait_kind_t kind, uint64_t key, uint32_t bits) {
    assert(kind == THREAD_WAIT_END && key != 0U && bits == UINT32_MAX);
}
bool thread_wait_cancel(void) { return false; }
kstatus_t thread_wait_finish(uint64_t ticks) {
    assert(ticks != THREAD_WAIT_FOREVER); /* a CPU that was silent is asked again */
    for (uint32_t i = 1U; i < NEW_THREAD; ++i) g_ends_after[i] -= g_ends_after[i] != 0U;
    if (g_in_wait) g_in_wait();
    return K_ERR_TIMEOUT;
}
void sched_sleep(uint64_t ticks) { (void)ticks; }
kstatus_t process_free_old_space(bh_process_t *process) {
    if (!process->old_space) return K_OK;
    if (g_space_busy != 0U) {
        --g_space_busy;
        return K_ERR_BUSY;
    }
    process->old_space = NULL;
    --g_spaces;
    return K_OK;
}
void mm_switch_active_aspace(uint32_t cpu, address_space_t *from, address_space_t *to) {
    (void)cpu;
    assert(from == &g_old && to == &g_new);
    for (uint32_t i = 1U; i < NEW_THREAD; ++i) assert(!g_exists[i]); /* nobody uses the old one */
}
kstatus_t user_thread_release(bh_thread_t *thread, uint32_t cpus, uint32_t priority) {
    assert(thread == &g_threads[NEW_THREAD] && cpus == 0U && priority == 0U);
    assert(g_process.addr_space == &g_new && g_process.main_thread == thread);
    assert(g_process.service_id == 0U); /* the new program was not launched as the service */
    g_released = true;
    return g_release_fails ? K_ERR_NO_RESOURCES : K_OK;
}
void process_record_end(bh_process_t *process, process_end_reason_t reason, int32_t status) {
    (void)process; (void)status;
    assert(reason == PROCESS_FAULTED);
    g_recorded = true;
}
kstatus_t process_end_threads(bh_process_t *process) { process->ending = true; return K_OK; }

/* --- The tests --- */
static void reset(uint32_t others) {
    memset(g_threads, 0, sizeof(g_threads));
    memset(g_ends_after, 0, sizeof(g_ends_after));
    for (uint32_t i = 0; i < THREADS; ++i) {
        g_threads[i].thread_id = 0x10U + i;
        g_threads[i].process = &g_process;
        g_exists[i] = i <= others;
    }
    g_process.addr_space = &g_old;
    g_process.old_space = NULL;
    g_process.main_thread = &g_threads[0];
    g_process.first_thread_id = g_threads[0].thread_id;
    g_process.ending = false;
    g_process.service_id = 7U;
    g_process.brk_start = g_process.brk_current = 0x77000U;
    g_spaces = 1U;
    g_steps_left = g_space_busy = 0U;
    g_released = g_recorded = g_release_fails = false;
    g_in_wait = NULL;
}

static const bh_user_image_t g_image = {.name = "next"};

static void check_unchanged(void) {
    assert(g_spaces == 1U && !g_exists[NEW_THREAD] && !g_released && g_long_work == 0U);
    assert(g_process.addr_space == &g_old && g_process.main_thread == &g_threads[0]);
    assert(g_process.brk_start == 0x77000U && g_process.brk_current == 0x77000U);
}

static void test_failures(void) {
    process_replacement_t next;
    uint32_t steps = 0U;
    for (;; ++steps) {
        reset(3U);
        g_steps_left = steps + 1U;
        if (process_replace_prepare(&g_image, &next) == K_OK) break;
        check_unchanged();
        for (uint32_t i = 0; i <= 3U; ++i) assert(g_exists[i]); /* and all threads run on */
    }
    assert(steps == 5U);
    process_replace_cancel(&next);
    check_unchanged();
}

static void start_new_program(void) {
    process_replacement_t next;
    assert(process_replace_prepare(&g_image, &next) == K_OK);
    assert(process_replace_thread(&next) == &g_threads[NEW_THREAD] && !g_released);
    if (setjmp(g_ended) == 0) process_replace_finish(&next);
    assert(g_released && g_process.addr_space == &g_new);
    assert(g_process.brk_start == 0x5000U && g_process.brk_current == 0x5000U);
    assert(g_process.first_thread_id == g_threads[NEW_THREAD].thread_id);
}

static void test_replaces(void) {
    reset(0U);
    start_new_program();
    assert(g_spaces == 1U && !g_process.old_space && !g_recorded);

    reset(4U); /* threads that end at different times */
    for (uint32_t i = 1U; i < NEW_THREAD; ++i) g_ends_after[i] = 2U * i;
    g_space_busy = 7U;
    start_new_program();
    assert(g_spaces == 1U && !g_process.old_space);

    /* A CPU that does not leave the old memory keeps it, and nothing else */
    reset(1U);
    g_space_busy = UINT32_MAX;
    start_new_program();
    assert(g_spaces == 2U && g_process.old_space == &g_old);
    /* The next time it may not load a third one */
    process_replacement_t next;
    g_process.addr_space = &g_new;
    g_released = false;
    assert(process_replace_prepare(&g_image, &next) == K_ERR_BUSY && g_spaces == 2U);

    reset(0U);
    g_release_fails = true;
    start_new_program();
    assert(g_recorded && g_process.ending); /* there is no program to go back to */
}

static void end_the_program(void) {
    g_process.ending = true;
    g_exists[NEW_THREAD] = false;
}
static void end_this_thread(void) { g_threads[0].terminate_pending = 1U; }

static void test_ended_meanwhile(void) {
    void (*const ways[])(void) = {end_the_program, end_this_thread};
    process_replacement_t next;
    for (uint32_t i = 0; i < 2U; ++i) {
        reset(2U);
        g_ends_after[2] = UINT32_MAX;
        g_in_wait = ways[i];
        assert(process_replace_prepare(&g_image, &next) == K_ERR_INTERRUPTED);
        check_unchanged();
        reset(0U);
        ways[i]();
        assert(process_replace_prepare(&g_image, &next) == K_ERR_INTERRUPTED);
        check_unchanged();
    }
}

int main(void) {
    test_failures();
    test_replaces();
    test_ended_meanwhile();
    printf("test_process_replace passed\n");
    return 0;
}
