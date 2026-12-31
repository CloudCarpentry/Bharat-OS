/* The threads of a Linux program: clone, exit, futex and sleeping */
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

#include "linux_errno.h"
#include "linux_family.h"
#include "linux_futex.h"
#include "linux_schedule.h"
#include "linux_signal.h"
#include "linux_thread.h"
#include "linux_types.h"
#include "process/user_thread.h"
#include "syscall/usercopy.h"
#include "time/ktime.h"
#include "trap/syscall_status.h"

#define THREAD_FLAGS 0x3D0F00U /* what glibc gives */
#define TICK_NS 4000000U
#define STACK 0x70001000U
#define TLS 0x71000000U
#define BAD_ADDRESS ((uintptr_t)8U)

static address_space_t g_space;
static bh_process_t g_process = {.process_id = 0x70U, .addr_space = &g_space};
static bh_thread_t g_threads[4];
static bh_thread_t *const g_main = &g_threads[0], *const g_other = &g_threads[1],
                   *const g_child = &g_threads[2];
static uint32_t g_exists; /* one bit for each of g_threads */
static bh_thread_t *g_current;
static const trap_frame_t g_frame = {.pc = 0x40001234U, .gpr = {[1] = 11U, [6] = 66U, [14] = 99U}};

static char g_log[256]; /* what the kernel was asked, in order */
static uint32_t g_creates_fail;
static kstatus_t g_copy_status, g_release_status;
static bool g_pointer_refused;
static uint64_t g_now, g_slept_ticks, g_wait_ticks;
static uint32_t g_wait_bits, g_wake_bits, g_wake_max, g_wake_result, g_move_max;
static uint64_t g_wake_key, g_move_from, g_move_to;
static kstatus_t g_wait_status;
static int32_t g_parent_tid, g_child_tid;

static void note(const char *what) { strcat(strcat(g_log, what), " "); }
static bool noted(const char *expected) {
    const bool same = strcmp(g_log, expected) == 0;
    if (!same) printf("  expected '%s', got '%s'\n", expected, g_log);
    g_log[0] = '\0';
    return same;
}

/* --- The kernel --- */
bh_status_t bh_copy_from_user(void *dst, const void *src, size_t n) {
    if ((uintptr_t)src <= BAD_ADDRESS) return BH_ERR_FAULT;
    memcpy(dst, src, n);
    return BH_OK;
}
bh_status_t bh_copy_to_user(void *dst, const void *src, size_t n) {
    if ((uintptr_t)dst <= BAD_ADDRESS) return BH_ERR_FAULT;
    memcpy(dst, src, n);
    return BH_OK;
}
kstatus_t arch_user_entry_copy(arch_user_entry_t *out, address_space_t *space,
                               const trap_frame_t *frame, uintptr_t sp) {
    assert(frame == &g_frame && space == &g_space);
    out->user_sp = sp;
    return g_copy_status;
}
/* As on RISC-V if the pointer is one of the registers */
static bool g_pointer_in_registers;
static uintptr_t g_pointer_register;
bool arch_user_entry_set_thread_pointer(arch_user_entry_t *entry, const uintptr_t *value) {
    assert(entry->user_sp == STACK);
    if (g_pointer_in_registers && value) g_pointer_register = *value;
    return g_pointer_in_registers;
}
bh_thread_t *user_thread_create(bh_process_t *process, const arch_user_entry_t *entry) {
    assert(process == &g_process && entry->user_sp == STACK);
    if (g_creates_fail != 0U) {
        --g_creates_fail;
        return NULL;
    }
    memset(g_child, 0, sizeof(*g_child));
    g_child->process = process;
    g_child->thread_id = 0x900020003ULL;
    g_child->base_priority = g_current->base_priority;
    g_exists |= 4U;
    note("create");
    return g_child;
}
kstatus_t user_thread_release(bh_thread_t *thread, uint32_t cpus, uint32_t priority) {
    assert(thread == g_child && cpus == 0U && priority == 0U);
    note("release");
    return g_release_status;
}
kstatus_t thread_destroy(bh_thread_t *thread) {
    assert(thread == g_child);
    g_exists &= ~4U;
    note("destroy");
    return K_OK;
}
kstatus_t sched_give_thread_pointer(bh_thread_t *thread, uintptr_t value) {
    if (g_pointer_refused) return K_ERR_UNSUPPORTED;
    thread->thread_pointer = value;
    return K_OK;
}
uintptr_t sched_thread_pointer(void) { return 0x1234U; }
bh_thread_t *process_next_thread(uint64_t process_id, uint32_t *cursor) {
    assert(process_id == g_process.process_id);
    while (*cursor < 4U) {
        const uint32_t i = (*cursor)++;
        if ((g_exists & (1U << i)) != 0U) return &g_threads[i];
    }
    return NULL;
}
kstatus_t user_thread_wait_for_end(const bh_process_t *process, uint64_t thread_id) {
    (void)process;
    for (uint32_t i = 0; i < 4U; ++i) {
        if ((g_exists & (1U << i)) != 0U && g_threads[i].thread_id == thread_id) {
            assert(&g_threads[i] != g_current);
            note("wait");
            if (g_wait_status != K_OK) return g_wait_status;
            g_exists &= ~(1U << i);
            return K_OK;
        }
    }
    assert(false);
    return K_ERR_NOT_FOUND;
}
static jmp_buf g_after_exit;
static long g_exit_status;
void user_process_exit(bh_process_t *process, int32_t status) {
    assert(process == &g_process);
    g_exit_status = status;
    note("end-all");
    longjmp(g_after_exit, 1);
}
bh_operation_result_t bh_sys_thread_exit(bh_syscall_ctx_t *ctx) {
    g_exit_status = (long)ctx->regs.arg[0];
    note("exit");
    return bh_op_result_value(0);
}
uint32_t thread_wake(const bh_process_t *process, thread_wait_kind_t kind, uint64_t key,
                     uint32_t bits, uint32_t max) {
    assert(process == &g_process && kind == THREAD_WAIT_WORD);
    g_wake_key = key; g_wake_bits = bits; g_wake_max = max;
    note("wake");
    return g_wake_result;
}
uint32_t thread_wait_move(const bh_process_t *process, uint64_t from, uint64_t to, uint32_t max) {
    assert(process == &g_process);
    g_move_from = from; g_move_to = to; g_move_max = max;
    note("move");
    return 5U;
}
kstatus_t user_word_wait(uintptr_t address, uint32_t expected, uint32_t bits, uint64_t ticks) {
    (void)address; (void)expected;
    g_wait_bits = bits; g_wait_ticks = ticks;
    if (g_wait_status == K_ERR_TIMEOUT && ticks != 0U)
        g_now += (ticks - 1U) * TICK_NS - 1U; /* ends a little too early */
    return g_wait_status;
}
uint64_t sched_ticks_for_ns(uint64_t ns) { return ns / TICK_NS + 1U; }
uint64_t bh_ktime_now(void) { return g_now; }

bh_thread_t *sched_current_thread(void) { return g_current; }
void sched_sleep(uint64_t ms) { assert(ms == 1U); note("sleep"); }
static uint32_t g_no_room; /* for so many requests to another CPU */
int sched_set_priority(uint64_t tid, uint32_t priority) {
    if (g_no_room != 0U) {
        --g_no_room;
        return K_ERR_NO_RESOURCES;
    }
    sched_find_thread_by_id(tid)->base_priority = priority;
    note("priority");
    return 0;
}

#if defined(BHARAT_SCHED_BUDGET_REQUIRED)
static bool g_has_budget = true;
bool sched_budget_permits(const bh_process_t *program, uint32_t cpus, uint32_t priority) {
    assert(program == &g_process && cpus == g_main->affinity_mask);
    return g_has_budget || priority <= SCHED_PRIORITY_WITHOUT_BUDGET ||
           priority >= BH_PROCESS_PRIORITY_SYSTEM;
}
#endif

/* --- linux_signal.c --- */
static bool g_signal_waits;       /* and interrupts every wait */
static uint64_t g_repeated_end;   /* the call is made again, and waits until then */
static uint64_t g_kept_end;
static linux_repeat_t g_repeat;
bool linux_signal_waits(void) { return g_signal_waits; }
bool linux_sleep_or_signal(uint64_t until) {
    if (g_signal_waits) return true;
    if (until > g_now) {
        g_slept_ticks += sched_ticks_for_ns(until - g_now);
        g_now = until;
    }
    return false;
}
long linux_interrupted(bh_syscall_ctx_t *ctx, linux_repeat_t repeat) {
    (void)ctx;
    g_repeat = repeat;
    return -LINUX_EINTR;
}
long linux_interrupted_until(bh_syscall_ctx_t *ctx, uint64_t end) {
    g_kept_end = end;
    return linux_interrupted(ctx, LINUX_REPEAT_UNHANDLED);
}
uint64_t linux_call_end(const bh_syscall_ctx_t *ctx, uint64_t end) {
    (void)ctx;
    return g_repeated_end != 0U ? g_repeated_end : end;
}
void linux_not_interrupted(const bh_syscall_ctx_t *ctx) {
    (void)ctx;
    g_repeated_end = 0U;
}
void linux_signals_new_thread(bh_thread_t *thread) {
    thread->personality_data[LINUX_THREAD_SIGNAL_MASK] =
        g_current->personality_data[LINUX_THREAD_SIGNAL_MASK];
}
void linux_signals_thread_ends(bh_process_t *process, uint64_t thread_id) {
    assert(process == &g_process);
    if (thread_id != g_current->thread_id) {
        note("forget"); /* a new thread that does not start */
        return;
    }
    /* Nobody gives it a signal any more */
    assert(g_current->personality_data[LINUX_THREAD_STATE] == LINUX_THREAD_LEAVES);
    note("pass-on");
}

void bh_thread_yield(void) { note("yield"); }
bh_thread_t *sched_find_thread_by_id(uint64_t tid) {
    for (uint32_t i = 0U; i < 4U; ++i)
        if ((g_exists & (1U << i)) != 0U && g_threads[i].thread_id == tid) return &g_threads[i];
    return NULL;
}
uint64_t sched_find_thread_number(const bh_process_t *process, uint32_t number) {
    assert(process == &g_process);
    return number == sched_thread_number(g_other->thread_id) ? g_other->thread_id : 0U;
}
uint32_t sched_allowed_cpus(const bh_thread_t *thread) { return thread->affinity_mask & 0xFU; }

long linux_program_number(const bh_process_t *process) { return (long)process->process_id; }
static uintptr_t g_fork_flags;
static bool g_fork_has_pointer;
long linux_fork(bh_syscall_ctx_t *ctx, uintptr_t flags, uintptr_t stack, uintptr_t parent_tid,
                uintptr_t child_tid, const uintptr_t *thread_pointer) {
    assert(ctx->process == &g_process && stack == 0U && parent_tid == (uintptr_t)&g_parent_tid &&
           child_tid == (uintptr_t)&g_child_tid && (!thread_pointer || *thread_pointer == TLS));
    g_fork_flags = flags;
    g_fork_has_pointer = thread_pointer != NULL;
    note("fork");
    return 77;
}

static long result_of(bh_operation_result_t (*call)(bh_syscall_ctx_t *), uintptr_t a, uintptr_t b,
                      uintptr_t c, uintptr_t d, uintptr_t e, uintptr_t f) {
    bh_syscall_ctx_t ctx = {.thread = g_current, .process = &g_process, .frame = &g_frame,
                            .regs.arg = {a, b, c, d, e, f}};
    const bh_operation_result_t result = call(&ctx);
    assert(result.domain != BH_STATUS_DOMAIN_KSTATUS);
    return (long)result.value;
}

static long clone_with(uintptr_t flags, uintptr_t stack) {
#if defined(__x86_64__)
    return result_of(linux_sys_clone, flags, stack, (uintptr_t)&g_parent_tid,
                     (uintptr_t)&g_child_tid, TLS, 0);
#else
    return result_of(linux_sys_clone, flags, stack, (uintptr_t)&g_parent_tid, TLS,
                     (uintptr_t)&g_child_tid, 0);
#endif
}

static void reset(void) {
    memset(g_threads, 0, sizeof(g_threads));
    g_main->process = g_other->process = &g_process;
    g_main->thread_id = 0x100000070ULL;
    g_other->thread_id = 0x200000070ULL; /* the same place in the table as the program's number */
    g_process.first_thread_id = g_main->thread_id;
    g_wait_status = K_OK;
    g_exists = 3U;
    g_current = g_main;
    g_creates_fail = 0U;
    g_copy_status = g_release_status = K_OK;
    g_pointer_refused = false;
    g_wake_result = 0U;
    g_parent_tid = g_child_tid = -1;
    g_slept_ticks = 0U;
    g_signal_waits = false;
    g_repeated_end = 0U;
    g_log[0] = '\0';
}

static void test_numbers(void) {
    reset();
    assert(result_of(linux_sys_gettid, 0, 0, 0, 0, 0, 0) == 0x70);
    const long other = linux_thread_number(g_other);
    assert(other != 0x70 && other > 0 && other < 0x20000000L);
    /* Another thread in the same place, and one on another CPU */
    g_other->thread_id += 1ULL << 32;
    assert(linux_thread_number(g_other) != other);
    g_other->thread_id = 0x200010070ULL;
    assert(linux_thread_number(g_other) != other);
    /* The last CPU and place, and the same place after many more threads */
    g_other->thread_id = 0x2001F007FULL;
    const long last = linux_thread_number(g_other);
    assert(last > 0 && last < 0x20000000L);
    for (uint64_t age = 1U; age < 32768U; age += age) {
        g_other->thread_id = 0x2001F007FULL + (age << 32);
        assert(linux_thread_number(g_other) != last && linux_thread_number(g_other) < 0x20000000L);
    }
}

/* The holder of a lock */
static void test_who_has_a_number(void) {
    reset();
    const long other = linux_thread_number(g_other);
    assert(linux_find_thread(&g_process, 0x70) == g_main->thread_id);
    assert(linux_find_thread(&g_process, other) == g_other->thread_id);
    assert(linux_find_thread(&g_process, other + 1) == 0U && linux_find_thread(&g_process, 0) == 0U);
    /* The program may have joined it already */
    g_other->personality_data[LINUX_THREAD_STATE] = LINUX_THREAD_LEAVES;
    assert(linux_find_thread(&g_process, other) == 0U);
    g_exists = 2U; /* the first thread has ended, and the program goes on */
    assert(linux_find_thread(&g_process, 0x70) == 0U);
}

static void test_clone(void) {
    reset();
    g_main->personality_data[LINUX_THREAD_SIGNAL_MASK] = 0xF0U;
    const long number = clone_with(THREAD_FLAGS, STACK);
    assert(number == linux_thread_number(g_child));
    assert(noted("create release "));
    assert(g_parent_tid == number && g_child_tid == -1); /* CLONE_CHILD_SETTID was not asked for */
    assert(g_child->thread_pointer == TLS);
    assert(g_child->personality_data[LINUX_THREAD_CLEAR_TID] == (uintptr_t)&g_child_tid);
    assert(g_child->personality_data[LINUX_THREAD_SIGNAL_MASK] == 0xF0U);

    /* None of the options */
    reset();
    assert(clone_with(0x10F00U, STACK) > 0);
    assert(g_parent_tid == -1 && g_child_tid == -1 && g_child->thread_pointer == 0x1234U);
    assert(g_child->personality_data[LINUX_THREAD_CLEAR_TID] == 0U);
    assert(clone_with(0x1010F00U, STACK) == g_child_tid);

    /* A copy of the program: what glibc gives, and with a new thread pointer */
    reset();
    assert(clone_with(0x1200011U, 0U) == 77 && g_fork_flags == 0x1200011U && !g_fork_has_pointer);
    /* posix_spawn() */
    assert(clone_with(0x4111U, 0U) == 77 && g_fork_flags == 0x11U && !g_fork_has_pointer);
    assert(clone_with(0x80011U, 0U) == 77 && g_fork_has_pointer && noted("fork fork fork "));

    /* A program that shares memory, one that sends no signal or another one at its end, a thread
     * that shares less, a new namespace, and a thread with a signal at the end */
    static const uintptr_t refused[] = {0U, 10U, 0x20000011U, 0x4011U, 0x111U, 0x4100U, 0x10E00U, 0x10D00U, 0x10B00U, 0x10700U,
                                        0xF00U, THREAD_FLAGS | 0x20000000U, THREAD_FLAGS | 17U};
    reset();
    for (uint32_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
        assert(clone_with(refused[i], STACK) == -LINUX_ENOSYS);
    assert(clone_with(THREAD_FLAGS, 0U) == -LINUX_EINVAL);
    g_copy_status = K_ERR_UNSUPPORTED;
    assert(clone_with(THREAD_FLAGS, STACK) == -LINUX_ENOSYS);
    g_copy_status = K_ERR_INVALID_ARG;
    assert(clone_with(THREAD_FLAGS, STACK) == -LINUX_EINVAL);
    assert(noted(""));
}

/* The kernel then has nothing to load for the thread, and must not be asked to */
static void test_thread_pointer_in_registers(void) {
    reset();
    g_pointer_in_registers = true;
    g_pointer_refused = true;
    g_pointer_register = 0x77U;
    assert(clone_with(0x10F00U, STACK) > 0 && g_pointer_register == 0x77U);
    assert(clone_with(THREAD_FLAGS, STACK) > 0 && g_pointer_register == TLS);
    assert(g_child->thread_pointer == 0U && noted("create release create release "));
    g_pointer_in_registers = false;
}

static void test_clone_that_fails(void) {
    reset();
    /* The program has joined a thread whose place is not free yet */
    g_creates_fail = 1U;
    g_other->personality_data[LINUX_THREAD_STATE] = LINUX_THREAD_LEAVES;
    assert(clone_with(THREAD_FLAGS, STACK) > 0 && noted("wait create release "));
    reset();
    g_creates_fail = 100U;
    g_other->personality_data[LINUX_THREAD_STATE] = LINUX_THREAD_LEAVES;
    assert(clone_with(THREAD_FLAGS, STACK) == -LINUX_EAGAIN && noted("wait "));
    /* The program ends while it waits */
    reset();
    g_creates_fail = 100U;
    g_other->personality_data[LINUX_THREAD_STATE] = LINUX_THREAD_LEAVES;
    g_wait_status = K_ERR_BAD_STATE;
    assert(clone_with(THREAD_FLAGS, STACK) == -LINUX_EAGAIN && noted("wait "));
    /* No thread leaves, so there is nothing to wait for */
    reset();
    g_creates_fail = 100U;
    assert(clone_with(THREAD_FLAGS, STACK) == -LINUX_EAGAIN && noted("") && g_slept_ticks == 0U);

    reset();
    g_pointer_refused = true;
    assert(clone_with(THREAD_FLAGS, STACK) == -LINUX_EPERM && noted("create destroy "));
    reset();
    assert(result_of(linux_sys_clone, THREAD_FLAGS, STACK, BAD_ADDRESS, 0, TLS, 0) == -LINUX_EFAULT);
    assert(noted("create forget destroy "));
    /* The kernel has destroyed the thread itself */
    reset();
    g_release_status = K_ERR_NO_RESOURCES;
    assert(clone_with(THREAD_FLAGS, STACK) == -LINUX_EAGAIN && noted("create release forget "));
}

static void test_exit(void) {
    reset();
    int32_t word = 7;
    g_current = g_other;
    assert(result_of(linux_sys_set_tid_address, (uintptr_t)&word, 0, 0, 0, 0, 0) ==
           linux_thread_number(g_other));
    (void)result_of(linux_sys_exit, 0, 0, 0, 0, 0, 0);
    assert(word == 0 && g_wake_key == (uintptr_t)&word && g_wake_max == 1U);
    assert(noted("pass-on wake exit "));

    /* An address that is gone by now, and none */
    g_other->personality_data[LINUX_THREAD_CLEAR_TID] = BAD_ADDRESS;
    (void)result_of(linux_sys_exit, 0, 0, 0, 0, 0, 0);
    (void)result_of(linux_sys_exit, 0, 0, 0, 0, 0, 0);
    assert(noted("pass-on exit pass-on exit "));

    /* The first thread leaves like any other. The number of the program stays its own. */
    reset();
    (void)result_of(linux_sys_exit, 0x105U, 0, 0, 0, 0, 0);
    assert(noted("pass-on exit ") && g_exit_status == 5 &&
           g_main->personality_data[LINUX_THREAD_STATE] == LINUX_THREAD_LEAVES);
    g_exists = 2U;
    g_current = g_other;
    g_other->affinity_mask = 1U;
    uint64_t cpus = 0U;
    assert(result_of(linux_sys_sched_getaffinity, 0x70, 8, (uintptr_t)&cpus, 0, 0, 0) == 8);
    assert(linux_thread_number(g_other) != 0x70);

    if (setjmp(g_after_exit) == 0) (void)result_of(linux_sys_exit_group, 0x1FFU, 0, 0, 0, 0, 0);
    assert(noted("end-all ") && g_exit_status == 0xFF);
}

static long set_policy(long number, uintptr_t policy, int32_t level) {
    return result_of(linux_sys_sched_setscheduler, (uintptr_t)number, policy, (uintptr_t)&level, 0, 0, 0);
}
static long policy_of(long number) {
    return result_of(linux_sys_sched_getscheduler, (uintptr_t)number, 0, 0, 0, 0, 0);
}
static int32_t level_of(long number) {
    int32_t level = -1;
    assert(result_of(linux_sys_sched_getparam, (uintptr_t)number, (uintptr_t)&level, 0, 0, 0, 0) == 0);
    return level;
}

static void test_priorities(void) {
    reset();
    g_process.priority_limit = LINUX_NORMAL_PRIORITY + 3U;
    assert(linux_schedule_limit(&g_process) == 3U);
    assert(policy_of(0) == LINUX_SCHED_OTHER && level_of(0) == 0);
    assert(set_policy(0, LINUX_SCHED_FIFO, 2) == 0 && noted("priority yield "));
    assert(g_main->base_priority == LINUX_NORMAL_PRIORITY + 2U && g_main->time_slice_ticks == UINT32_MAX);
    assert(policy_of(0x70) == LINUX_SCHED_FIFO && level_of(0x70) == 2);

    /* Another thread, perhaps on another CPU, which has no place for the request yet */
    const long other = linux_thread_number(g_other);
    g_no_room = 2U;
    assert(set_policy(other, LINUX_SCHED_RR, 3) == 0 && noted("sleep sleep priority "));
    assert(g_other->base_priority == LINUX_NORMAL_PRIORITY + 3U &&
           g_other->time_slice_ticks == SCHED_DEFAULT_SLICE_TICKS);
    int32_t level = 1;
    assert(result_of(linux_sys_sched_setparam, (uintptr_t)other, (uintptr_t)&level, 0, 0, 0, 0) == 0);
    assert(policy_of(other) == LINUX_SCHED_RR && level_of(other) == 1);
    assert(noted("priority "));

    /* A new thread has what its parent has */
    assert(clone_with(THREAD_FLAGS, STACK) > 0 && noted("create release "));
    assert(g_child->personality_data[LINUX_THREAD_SCHEDULE] ==
               g_main->personality_data[LINUX_THREAD_SCHEDULE] && g_child->time_slice_ticks == UINT32_MAX);

    /* What the launcher does not allow, what does not exist, and what makes no sense */
    assert(set_policy(0, LINUX_SCHED_FIFO, 4) == -LINUX_EPERM);
    assert(set_policy(0, LINUX_SCHED_FIFO, (int32_t)LINUX_RT_LEVELS + 1) == -LINUX_EINVAL);
    assert(set_policy(0, LINUX_SCHED_FIFO, 0) == -LINUX_EINVAL);
    assert(set_policy(0, LINUX_SCHED_FIFO, -1) == -LINUX_EINVAL);
    assert(set_policy(0, LINUX_SCHED_OTHER, 1) == -LINUX_EINVAL);
    assert(set_policy(0, 3U, 0) == -LINUX_EINVAL && set_policy(0, 6U, 1) == -LINUX_EINVAL);
    assert(set_policy(-1, LINUX_SCHED_FIFO, 1) == -LINUX_EINVAL);
    assert(set_policy(0x99, LINUX_SCHED_FIFO, 1) == -LINUX_ESRCH && policy_of(0x99) == -LINUX_ESRCH);
    assert(result_of(linux_sys_sched_setscheduler, 0, 1U, 0, 0, 0, 0) == -LINUX_EINVAL);
    assert(result_of(linux_sys_sched_setscheduler, 0, 1U, BAD_ADDRESS, 0, 0, 0) == -LINUX_EFAULT);
    assert(result_of(linux_sys_sched_getparam, 0, 0, 0, 0, 0, 0) == -LINUX_EINVAL);
    assert(result_of(linux_sys_sched_getparam, 0, BAD_ADDRESS, 0, 0, 0, 0) == -LINUX_EFAULT);
    assert(noted("") && policy_of(0) == LINUX_SCHED_FIFO && level_of(0) == 2);
    assert(set_policy(0, LINUX_SCHED_OTHER, 0) == 0 && g_main->base_priority == LINUX_NORMAL_PRIORITY);
    assert(g_main->time_slice_ticks == SCHED_DEFAULT_SLICE_TICKS && noted("priority yield "));

    /* A program for the background stays there, and none reaches the system services */
    g_process.priority_limit = BH_PROCESS_PRIORITY_BACKGROUND;
    assert(linux_schedule_limit(&g_process) == 0U);
    assert(set_policy(0, LINUX_SCHED_RR, 1) == -LINUX_EPERM && set_policy(0, LINUX_SCHED_OTHER, 0) == 0);
    assert(g_main->base_priority == BH_PROCESS_PRIORITY_BACKGROUND);
    g_process.priority_limit = SCHED_MAX_PRIORITY;
    assert(linux_schedule_limit(&g_process) == LINUX_RT_LEVELS);
    assert(set_policy(0, LINUX_SCHED_RR, (int32_t)LINUX_RT_LEVELS) == 0);
    assert(g_main->base_priority == BH_PROCESS_PRIORITY_SYSTEM - 1U);
    g_process.priority_limit = 0U;

    assert(result_of(linux_sys_sched_get_priority_max, LINUX_SCHED_RR, 0, 0, 0, 0, 0) == (long)LINUX_RT_LEVELS);
    assert(result_of(linux_sys_sched_get_priority_min, LINUX_SCHED_FIFO, 0, 0, 0, 0, 0) == 1);
    assert(result_of(linux_sys_sched_get_priority_max, LINUX_SCHED_OTHER, 0, 0, 0, 0, 0) == 0);
    assert(result_of(linux_sys_sched_get_priority_min, 9U, 0, 0, 0, 0, 0) == -LINUX_EINVAL);
}

#if defined(BHARAT_SCHED_BUDGET_REQUIRED)
static void test_priorities_need_a_budget(void) {
    reset();
    g_has_budget = false;
    g_process.priority_limit = LINUX_NORMAL_PRIORITY + 3U;
    assert(set_policy(0, LINUX_SCHED_FIFO, 1) == -LINUX_EPERM && noted(""));
    assert(policy_of(0) == LINUX_SCHED_OTHER && level_of(0) == 0);
    /* Without one it is still a normal program for itself */
    assert(set_policy(0, LINUX_SCHED_OTHER, 0) == 0 && noted("priority yield "));
    assert(g_main->base_priority == SCHED_PRIORITY_WITHOUT_BUDGET);

    g_has_budget = true;
    assert(set_policy(0, LINUX_SCHED_FIFO, 2) == 0 && noted("priority yield "));
    assert(g_main->base_priority == LINUX_NORMAL_PRIORITY + 2U);
    /* The first thread of a copy got a lower priority from the kernel */
    memset(g_child, 0, sizeof(*g_child));
    g_child->base_priority = SCHED_PRIORITY_WITHOUT_BUDGET;
    linux_schedule_new_thread(g_child);
    assert(g_child->personality_data[LINUX_THREAD_SCHEDULE] == LINUX_SCHED_OTHER &&
           g_child->time_slice_ticks == SCHED_DEFAULT_SLICE_TICKS);
    g_process.priority_limit = 0U;
}
#endif

static long futex(uint32_t *word, uint32_t operation, uint32_t value, uintptr_t fourth,
                  uintptr_t second, uint32_t last) {
    return result_of(linux_futex_dispatch, (uintptr_t)word, operation, value, fourth, second, last);
}

static void test_futex_wait(void) {
    reset();
    uint32_t word = 1U;
    linux_timespec_t time = {.tv_sec = 2, .tv_nsec = 4000000};
    const uint64_t two_seconds = 2000000000ULL;
    g_now = two_seconds;
    g_wait_status = K_ERR_TIMEOUT;

    /* A length, and then a point in time */
    assert(futex(&word, FUTEX_WAIT, 1U, (uintptr_t)&time, 0, 0) == -LINUX_ETIMEDOUT);
    assert(g_wait_ticks == 502U && g_wait_bits == UINT32_MAX);
    assert(g_now >= two_seconds + 2004000000ULL);
    g_now = two_seconds;
    assert(futex(&word, FUTEX_WAIT_BITSET | FUTEX_PRIVATE_FLAG, 1U, (uintptr_t)&time, 0, 6U) ==
           -LINUX_ETIMEDOUT);
    assert(g_wait_ticks == 2U && g_wait_bits == 6U && g_now >= 2004000000ULL);
    g_now = 2 * two_seconds; /* the point is in the past */
    assert(futex(&word, FUTEX_WAIT_BITSET, 1U, (uintptr_t)&time, 0, 6U) == -LINUX_ETIMEDOUT);
    assert(g_wait_ticks == 0U);

    /* The time of day matters only if there is one */
    g_wait_status = K_OK;
    const uint32_t day = FUTEX_WAIT_BITSET | FUTEX_CLOCK_REALTIME;
    assert(futex(&word, day, 1U, (uintptr_t)&time, 0, 1U) == -LINUX_ENOSYS);
    assert(futex(&word, day, 1U, 0, 0, 1U) == 0 && g_wait_ticks == THREAD_WAIT_FOREVER);

    g_wait_status = K_ERR_AGAIN;
    assert(futex(&word, FUTEX_WAIT, 2U, 0, 0, 0) == -LINUX_EAGAIN);
    g_wait_status = K_ERR_FAULT;
    assert(futex(&word, FUTEX_WAIT, 2U, 0, 0, 0) == -LINUX_EFAULT);
    assert(futex(&word, FUTEX_WAIT, 1U, BAD_ADDRESS, 0, 0) == -LINUX_EFAULT);
    assert(futex(&word, FUTEX_WAIT_BITSET, 1U, 0, 0, 0U) == -LINUX_EINVAL);
    assert(futex((uint32_t *)((uintptr_t)&word + 1U), FUTEX_WAIT, 1U, 0, 0, 0) == -LINUX_EINVAL);
    time.tv_nsec = 1000000000;
    assert(futex(&word, FUTEX_WAIT, 1U, (uintptr_t)&time, 0, 0) == -LINUX_EINVAL);
    time = (linux_timespec_t){.tv_sec = -1};
    assert(futex(&word, FUTEX_WAIT, 1U, (uintptr_t)&time, 0, 0) == -LINUX_EINVAL);
    time = (linux_timespec_t){.tv_sec = INT64_MAX}; /* must not turn into a short time */
    g_wait_status = K_OK;
    g_now = 0U;
    assert(futex(&word, FUTEX_WAIT, 1U, (uintptr_t)&time, 0, 0) == 0);
    assert(g_wait_ticks == UINT64_MAX / TICK_NS + 1U);
}

static void test_futex_and_signals(void) {
    reset();
    uint32_t word = 1U;
    const linux_timespec_t time = {.tv_nsec = 4000000};
    /* A signal that another thread took is as good as a wake-up without a reason */
    g_wait_status = K_ERR_INTERRUPTED;
    assert(futex(&word, FUTEX_WAIT, 1U, 0, 0, 0) == 0);
    g_signal_waits = true;
    assert(futex(&word, FUTEX_WAIT, 1U, 0, 0, 0) == -LINUX_EINTR);
    assert(g_repeat == LINUX_REPEAT_BY_ACTION);
    g_now = 1000U;
    assert(futex(&word, FUTEX_WAIT, 1U, (uintptr_t)&time, 0, 0) == -LINUX_EINTR);
    assert(g_repeat == LINUX_REPEAT_UNHANDLED && g_kept_end == 4001000U);
    /* The repeated call does not wait for the whole time again */
    g_wait_status = K_OK;
    g_repeated_end = 4001000U;
    g_now = 4000999U;
    assert(futex(&word, FUTEX_WAIT, 1U, (uintptr_t)&time, 0, 0) == 0 && g_wait_ticks == 1U);
}

static void test_futex_wake(void) {
    reset();
    uint32_t words[2] = {1U, 0U};
    const uintptr_t from = (uintptr_t)&words[0];
    const uintptr_t to = (uintptr_t)&words[1];
    g_wake_result = 2U;
    assert(futex(words, FUTEX_WAKE | FUTEX_PRIVATE_FLAG, 3U, 0, 0, 0) == 2);
    assert(g_wake_key == from && g_wake_max == 3U && g_wake_bits == UINT32_MAX);
    assert(futex(words, FUTEX_WAKE_BITSET, 3U, 0, 0, 8U) == 2 && g_wake_bits == 8U);
    assert(futex(words, FUTEX_WAKE_BITSET, 3U, 0, 0, 0U) == -LINUX_EINVAL);
    assert(noted("wake wake "));

    assert(futex(words, FUTEX_REQUEUE, 1U, 9U, to, 0) == 7);
    assert(g_wake_max == 1U && g_move_from == from && g_move_to == to && g_move_max == 9U);
    assert(futex(words, FUTEX_CMP_REQUEUE, 1U, 9U, to, 1U) == 7);
    assert(noted("wake move wake move "));
    assert(futex(words, FUTEX_CMP_REQUEUE, 1U, 9U, to, 2U) == -LINUX_EAGAIN);
    assert(futex(words, FUTEX_REQUEUE, 1U, 9U, to + 1U, 0) == -LINUX_EINVAL);
    assert(futex(words, FUTEX_REQUEUE, UINT32_MAX, 9U, to, 0) == -LINUX_EINVAL);
    assert(futex(words, FUTEX_WAKE_OP, 1U, 1U, to, 0) == -LINUX_ENOSYS);
    assert(futex(words, FUTEX_LOCK_PI, 1U, 1U, to, 0) == -LINUX_ENOSYS);
    assert(noted(""));
}

static void test_sleep(void) {
    reset();
    linux_timespec_t time = {.tv_nsec = 20000000};
    g_now = 1000U;
    assert(result_of(linux_sys_nanosleep, (uintptr_t)&time, 0, 0, 0, 0, 0) == 0);
    assert(g_now >= 1000U + 20000000U);
    /* Until a point in time, which may have passed */
    time.tv_nsec = 60000000;
    assert(result_of(linux_sys_clock_nanosleep, 1U, 1U, (uintptr_t)&time, 0, 0, 0) == 0);
    assert(g_now >= 60000000U && g_now < 80000000U);
    g_slept_ticks = 0U;
    assert(result_of(linux_sys_clock_nanosleep, 1U, 1U, (uintptr_t)&time, 0, 0, 0) == 0);
    assert(g_slept_ticks == 0U);
    /* A length on the clock of the day, as glibc asks for, but no point in time */
    assert(result_of(linux_sys_clock_nanosleep, 0U, 0U, (uintptr_t)&time, 0, 0, 0) == 0);
    assert(g_slept_ticks != 0U);
    assert(result_of(linux_sys_clock_nanosleep, 0U, 1U, (uintptr_t)&time, 0, 0, 0) == -LINUX_EINVAL);
    assert(result_of(linux_sys_clock_nanosleep, 2U, 0U, (uintptr_t)&time, 0, 0, 0) == -LINUX_EINVAL);
    assert(result_of(linux_sys_nanosleep, BAD_ADDRESS, 0, 0, 0, 0, 0) == -LINUX_EFAULT);
}

static void test_sleep_and_signals(void) {
    reset();
    linux_timespec_t time = {.tv_sec = 3, .tv_nsec = 20};
    linux_timespec_t left = {0};
    g_now = 1000U;
    g_repeated_end = 2500001000ULL; /* the program is told how much is left of the first call */
    g_signal_waits = true;
    assert(result_of(linux_sys_nanosleep, (uintptr_t)&time, (uintptr_t)&left, 0, 0, 0, 0) ==
           -LINUX_EINTR);
    assert(left.tv_sec == 2 && left.tv_nsec == 500000000 && g_kept_end == 2500001000ULL);
    assert(result_of(linux_sys_nanosleep, (uintptr_t)&time, BAD_ADDRESS, 0, 0, 0, 0) ==
           -LINUX_EFAULT);
    /* There is nothing left of a point in time */
    left.tv_sec = 77;
    assert(result_of(linux_sys_clock_nanosleep, 1U, 1U, (uintptr_t)&time, (uintptr_t)&left, 0, 0) ==
           -LINUX_EINTR && left.tv_sec == 77);
    /* The time was changed before the call was made again */
    time.tv_nsec = -1;
    assert(result_of(linux_sys_nanosleep, (uintptr_t)&time, 0, 0, 0, 0, 0) == -LINUX_EINVAL);
    assert(g_repeated_end == 0U);
}

static void test_cpus(void) {
    reset();
    uint64_t cpus = 0U;
    g_main->affinity_mask = UINT32_MAX;
    assert(result_of(linux_sys_sched_getaffinity, 0, 128, (uintptr_t)&cpus, 0, 0, 0) == 8);
    assert(cpus == 0xFU);
    g_main->affinity_mask = 0x12U;
    assert(result_of(linux_sys_sched_getaffinity, 0x70, 8, (uintptr_t)&cpus, 0, 0, 0) == 8);
    assert(cpus == 0x2U);
    assert(result_of(linux_sys_sched_getaffinity, 0, 4, (uintptr_t)&cpus, 0, 0, 0) == -LINUX_EINVAL);
    assert(result_of(linux_sys_sched_getaffinity, 9, 8, (uintptr_t)&cpus, 0, 0, 0) == -LINUX_ESRCH);
    assert(result_of(linux_sys_sched_getaffinity, 0, 8, BAD_ADDRESS, 0, 0, 0) == -LINUX_EFAULT);
    assert(result_of(linux_sys_sched_yield, 0, 0, 0, 0, 0, 0) == 0 && noted("yield "));
}

int main(void) {
    test_numbers();
    test_who_has_a_number();
    test_clone();
    test_thread_pointer_in_registers();
    test_clone_that_fails();
    test_exit();
    test_priorities();
#if defined(BHARAT_SCHED_BUDGET_REQUIRED)
    test_priorities_need_a_budget();
#endif
    test_futex_wait();
    test_futex_and_signals();
    test_futex_wake();
    test_sleep();
    test_sleep_and_signals();
    test_cpus();
    printf("test_linux_threads passed\n");
    return 0;
}
