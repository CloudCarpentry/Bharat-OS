/* fork(), wait4() and the end of programs that descend from each other */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <bharat/uapi/bootstrap/service_launch.h>

#include "linux_schedule.h"
#include "linux_errno.h"
#include "linux_family.h"
#include "linux_group.h"
#include "linux_thread.h"
#include "process/process_copy.h"
#include "process/user_thread.h"
#include "syscall/usercopy.h"

#define PROCESSES 6U
#define BAD_ADDRESS ((uintptr_t)8U)
#define NO_HANG 1U

typedef struct {
    bool in_use;
    process_end_reason_t ended;
    int32_t status;
    uint32_t end_calls;
    bh_process_t process;
    bh_thread_t thread;
} program_t;

static program_t g_programs[PROCESSES];
static bh_process_t *const g_first = &g_programs[0].process;
static bh_thread_t *g_current;
static kstatus_t g_copy_status, g_release_status;
static const uintptr_t *g_pointer_given;
static uintptr_t g_sp_given;
static demand_copy_t g_way_given;
static uint32_t g_discarded;
static int32_t g_child_word; /* in the memory of the copy */
static uint32_t g_woken;
static void (*g_while_waiting)(void);

/* --- The kernel --- */
static program_t *program_of(const bh_process_t *process) {
    for (uint32_t i = 0; i < PROCESSES; ++i)
        if (&g_programs[i].process == process) return &g_programs[i];
    abort();
}
bh_status_t bh_copy_to_user(void *dst, const void *src, size_t n) {
    if ((uintptr_t)dst <= BAD_ADDRESS) return BH_ERR_FAULT;
    memcpy(dst, src, n);
    return BH_OK;
}
bh_process_t *process_next(uint32_t *cursor) {
    while (*cursor < PROCESSES) {
        program_t *program = &g_programs[(*cursor)++];
        if (program->in_use) return &program->process;
    }
    return NULL;
}
process_end_reason_t process_ended_by(const bh_process_t *process, int32_t *status) {
    *status = program_of(process)->status;
    return program_of(process)->ended;
}
void process_usage(const bh_process_t *process, sched_usage_t *out) {
    *out = process->ended_usage;
}
void sched_usage_add(sched_usage_t *sum, const sched_usage_t *more) {
    sum->faults += more->faults;
    sum->moves += more->moves;
}
void process_record_end(bh_process_t *process, process_end_reason_t reason, int32_t status) {
    assert(reason == PROCESS_TERMINATED && status == 0);
    (void)process;
}
kstatus_t process_end_threads(bh_process_t *process) {
    ++program_of(process)->end_calls;
    return K_OK;
}
kstatus_t process_destroy(bh_process_t *process) {
    program_t *program = program_of(process);
    assert(program->in_use && program->ended != PROCESS_RUNS);
    free(process->personality_data);
    memset(program, 0, sizeof(*program));
    return K_OK;
}
kstatus_t process_copy_current(const trap_frame_t *frame, uintptr_t sp, const uintptr_t *pointer,
                               demand_copy_t how, bh_process_t **out) {
    assert(frame->sp == 0x7000U);
    g_way_given = how;
    if (g_copy_status != K_OK) return g_copy_status;
    g_sp_given = sp;
    g_pointer_given = pointer;
    static uint64_t next_id = 0x900000100ULL;
    for (uint32_t i = 1U; i < PROCESSES; ++i) {
        program_t *program = &g_programs[i];
        if (program->in_use) continue;
        *program = (program_t){.in_use = true, .ended = PROCESS_RUNS};
        program->process.process_id = next_id++;
        program->process.personality.kind = BH_PERSONALITY_LINUX;
        program->process.main_thread = &program->thread;
        program->thread.process = &program->process;
        *out = &program->process;
        return K_OK;
    }
    return K_ERR_NO_RESOURCES;
}
void process_copy_discard(bh_process_t *copy) {
    ++g_discarded;
    program_of(copy)->ended = PROCESS_TERMINATED;
    (void)process_destroy(copy);
}
kstatus_t process_copy_write(const bh_process_t *copy, uintptr_t address, const void *bytes,
                             size_t size) {
    (void)copy;
    if (address <= BAD_ADDRESS) return K_ERR_FAULT;
    assert(address == (uintptr_t)&g_child_word && size == sizeof(g_child_word));
    memcpy(&g_child_word, bytes, size);
    return K_OK;
}
/* --- linux_signal.c --- */
static linux_signal_info_t g_told; /* what the parent got last */
static const bh_process_t *g_told_parent;
static bool g_ignores_children, g_signal_waits;
bool linux_signal_child_ended(bh_process_t *parent, const linux_signal_info_t *info) {
    g_told_parent = parent;
    g_told = *info;
    return !g_ignores_children;
}
void linux_signal_child_changed(bh_process_t *parent, const linux_signal_info_t *info) {
    (void)linux_signal_child_ended(parent, info);
}
static uint32_t g_hung_up, g_continued; /* how many got these signals */
long linux_signal_send(bh_process_t *process, bh_thread_t *thread,
                       const linux_signal_info_t *info) {
    assert(!thread && process->personality_data);
    if (info->number == LINUX_SIGHUP) ++g_hung_up;
    if (info->number == LINUX_SIGCONT) {
        assert(g_hung_up > 0U);
        ++g_continued;
    }
    return 0;
}
bool linux_signal_waits(void) { return g_signal_waits; }
long linux_interrupted(bh_syscall_ctx_t *ctx, linux_repeat_t repeat) {
    (void)ctx;
    assert(repeat == LINUX_REPEAT_BY_ACTION);
    return -LINUX_EINTR;
}
void linux_schedule_new_thread(bh_thread_t *thread) { assert(thread); }
void linux_signals_new_thread(bh_thread_t *thread) {
    thread->personality_data[LINUX_THREAD_SIGNAL_MASK] =
        g_current->personality_data[LINUX_THREAD_SIGNAL_MASK];
}

kstatus_t user_thread_release(bh_thread_t *thread, uint32_t cpus, uint32_t priority) {
    assert(thread->process && cpus == 0U && priority == 0U);
    return g_release_status;
}
static bool g_states_fail;
static kstatus_t g_offers_status;
kstatus_t linux_copy_offers(const struct bh_process *from, linux_process_state_t *to_state,
                            struct bh_process *to) {
    assert(from->personality_data && to_state && !to->personality_data);
    return g_offers_status;
}
linux_process_state_t *linux_get_or_create_process_state(struct bh_process *process) {
    return process->personality_data;
}
linux_process_state_t *linux_copy_process_state(const linux_process_state_t *from) {
    linux_process_state_t *copy = g_states_fail ? NULL : calloc(1, sizeof(*copy));
    if (copy) {
        copy->group = from->group;
        copy->session = from->session;
    }
    return copy;
}
bh_thread_t *sched_current_thread(void) { return g_current; }
void arch_cpu_relax(void) {}
void thread_wait_begin(thread_wait_kind_t kind, uint64_t key, uint32_t bits) {
    (void)kind; (void)key; (void)bits;
}
bool thread_wait_cancel(void) { return false; }
kstatus_t thread_wait_finish_until(uint64_t time) {
    assert(time == THREAD_WAIT_FOREVER && g_while_waiting); /* or it would never end */
    void (*const change)(void) = g_while_waiting;
    if (g_signal_waits) {
        change();
        return K_ERR_INTERRUPTED;
    }
    g_while_waiting = NULL;
    change();
    assert(g_woken > 0U);
    return K_OK;
}
kstatus_t thread_wait_finish(uint64_t ticks) { return thread_wait_finish_until(ticks); }
uint32_t thread_wake(const bh_process_t *process, thread_wait_kind_t kind, uint64_t key,
                     uint32_t bits, uint32_t max) {
    (void)process; (void)kind; (void)key; (void)bits; (void)max;
    return ++g_woken;
}
uint64_t sched_time_at_ns(uint64_t ns) { return ns; }
uint64_t bh_ktime_now(void) { return 0U; }

/* --- The tests --- */
static linux_process_state_t *state(const bh_process_t *process) { return process->personality_data; }

static void reset(void) {
    for (uint32_t i = 0; i < PROCESSES; ++i) free(g_programs[i].process.personality_data);
    memset(g_programs, 0, sizeof(g_programs));
    g_programs[0].in_use = true;
    g_first->process_id = 0x70U;
    g_first->personality.kind = BH_PERSONALITY_LINUX;
    g_first->personality_data = calloc(1, sizeof(linux_process_state_t));
    state(g_first)->first_id = 0x70U;
    state(g_first)->group = state(g_first)->session = 0x70;
    g_programs[0].thread.process = g_first;
    g_programs[0].thread.thread_id = 0x33U;
    g_current = &g_programs[0].thread;
    g_copy_status = g_release_status = K_OK;
    g_states_fail = false;
    g_offers_status = K_OK;
    g_discarded = g_woken = 0U;
    g_ignores_children = g_signal_waits = false;
    g_told_parent = NULL;
    g_hung_up = g_continued = 0U;
}

kstatus_t sched_begin_kernel_work(void) { return K_OK; }
bool demand_can_copy(const address_space_t *aspace, demand_copy_t how) { (void)aspace; (void)how; return true; }
kstatus_t vm_choose_copied(address_space_t *aspace, uintptr_t address, size_t length, uint32_t set,
                           uint32_t clear) {
    (void)aspace; (void)address; (void)length; (void)set; (void)clear;
    return K_OK;
}

static bh_syscall_ctx_t call_from(bh_process_t *process) {
    static trap_frame_t frame = {.sp = 0x7000U};
    return (bh_syscall_ctx_t){.process = process, .thread = &program_of(process)->thread,
                              .frame = &frame};
}

static bh_process_t *fork_from(bh_process_t *parent) {
    bh_syscall_ctx_t ctx = call_from(parent);
    const long number = linux_fork(&ctx, 0U, 0U, 0U, 0U, NULL);
    for (uint32_t i = 0; i < PROCESSES; ++i)
        if (g_programs[i].in_use && linux_program_number(&g_programs[i].process) == number)
            return &g_programs[i].process;
    abort();
}

static long wait_from(bh_process_t *parent, long number, int32_t *status, uint32_t options) {
    bh_syscall_ctx_t ctx = call_from(parent);
    ctx.regs.arg[0] = (uintptr_t)number;
    ctx.regs.arg[1] = (uintptr_t)status;
    ctx.regs.arg[2] = options;
    return (long)linux_sys_wait4(&ctx).value;
}

static void end(bh_process_t *process, process_end_reason_t reason, int32_t status) {
    program_of(process)->ended = reason;
    program_of(process)->status = status;
}

static void test_fork(void) {
    reset();
    bh_syscall_ctx_t ctx = call_from(g_first);
    int32_t parent_word = 0;
    const uintptr_t pointer = 5U;
    ctx.thread->personality_data[LINUX_THREAD_STACK] = 0x5000U;
    ctx.thread->personality_data[LINUX_THREAD_STACK_SIZE] = 0x800U;
    ctx.thread->personality_data[LINUX_THREAD_PENDING] = 1U;
    ctx.thread->personality_data[LINUX_THREAD_SIGNAL_MASK] = 0xF0U;
    const long number = linux_fork(&ctx, LINUX_CLONE_CHILD_SETTID | LINUX_CLONE_CHILD_CLEARTID |
                                   LINUX_CLONE_PARENT_SETTID, 0U, (uintptr_t)&parent_word,
                                   (uintptr_t)&g_child_word, &pointer);
    const bh_process_t *child = &g_programs[1].process;
    assert(number == 0x100 && parent_word == number && g_child_word == number);
    assert(g_sp_given == 0x7000U && g_pointer_given == &pointer);
    assert(child->main_thread->personality_data[LINUX_THREAD_SIGNAL_MASK] == 0xF0U);
    assert(child->main_thread->personality_data[LINUX_THREAD_STACK] == 0x5000U &&
           child->main_thread->personality_data[LINUX_THREAD_STACK_SIZE] == 0x800U &&
           child->main_thread->personality_data[LINUX_THREAD_PENDING] == 0U);
    assert(child->main_thread->personality_data[LINUX_THREAD_CLEAR_TID] == (uintptr_t)&g_child_word);
    assert(child->exit_source == &state(g_first)->children && !child->unattended);
    ctx = call_from(&g_programs[1].process);
    assert(linux_sys_getppid(&ctx).value == 0x70);
    ctx = call_from(g_first);
    assert(linux_sys_getppid(&ctx).value == 0);
    assert(linux_fork(&ctx, 0U, 0x6000U, 0U, 0U, NULL) > 0 && g_sp_given == 0x6000U);
    assert(g_way_given == DEMAND_COPY_ON_WRITE);
    state(g_first)->copy_strategy = BH_COPY_AT_ONCE;
    assert(linux_fork(&ctx, 0U, 0U, 0U, 0U, NULL) > 0 && g_way_given == DEMAND_COPY_NOW);
    state(g_first)->copy_strategy = BH_COPY_AUTOMATIC;
}

static void test_fork_that_fails(void) {
    static const struct { kstatus_t status; long error; } cases[] = {
        {K_ERR_UNSUPPORTED, -LINUX_ENOSYS}, {K_ERR_NO_MEMORY, -LINUX_ENOMEM},
        {K_ERR_QUOTA_EXCEEDED, -LINUX_EAGAIN}, {K_ERR_NO_RESOURCES, -LINUX_EAGAIN}};
    reset();
    bh_syscall_ctx_t ctx = call_from(g_first);
    for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        g_copy_status = cases[i].status;
        assert(linux_fork(&ctx, 0U, 0U, 0U, 0U, NULL) == cases[i].error);
    }
    g_copy_status = K_OK;
    g_states_fail = true;
    assert(linux_fork(&ctx, 0U, 0U, 0U, 0U, NULL) == -LINUX_ENOMEM && g_discarded == 1U);
    g_states_fail = false;
    g_offers_status = K_ERR_NO_RESOURCES;
    assert(linux_fork(&ctx, 0U, 0U, 0U, 0U, NULL) == -LINUX_EAGAIN && g_discarded == 2U);
    g_offers_status = K_OK;
    g_discarded = 1U;
    g_states_fail = false;
    assert(linux_fork(&ctx, LINUX_CLONE_CHILD_SETTID, 0U, 0U, BAD_ADDRESS, NULL) == -LINUX_EFAULT);
    assert(linux_fork(&ctx, LINUX_CLONE_PARENT_SETTID, 0U, BAD_ADDRESS, 0U, NULL) == -LINUX_EFAULT);
    g_release_status = K_ERR_NO_RESOURCES;
    assert(linux_fork(&ctx, 0U, 0U, 0U, 0U, NULL) == -LINUX_EAGAIN && g_discarded == 4U);
    for (uint32_t i = 1U; i < PROCESSES; ++i) assert(!g_programs[i].in_use);
    assert(wait_from(g_first, -1, NULL, 0U) == -LINUX_ECHILD);
}

static void test_wait(void) {
    reset();
    int32_t status = -1;
    bh_process_t *a = fork_from(g_first), *b = fork_from(g_first), *c = fork_from(g_first);
    bh_process_t *of_a = fork_from(a);
    const long number_a = linux_program_number(a), number_b = linux_program_number(b),
               number_c = linux_program_number(c);
    assert(wait_from(g_first, -1, &status, NO_HANG) == 0 && status == -1);
    /* Not its own child, and a group that does not exist */
    end(of_a, PROCESS_EXITED, 1);
    assert(wait_from(g_first, -1, &status, NO_HANG) == 0);
    assert(wait_from(g_first, linux_program_number(of_a), &status, 0U) == -LINUX_ECHILD);
    assert(wait_from(g_first, -5, &status, 0U) == -LINUX_ECHILD);
    assert(wait_from(g_first, -1, &status, 0x1000U) == -LINUX_EINVAL);
    bh_syscall_ctx_t ctx = call_from(g_first);
    ctx.regs.arg[0] = (uintptr_t)-1;
    ctx.regs.arg[3] = 0x5000U; /* wants to know what the child used */
    assert(linux_sys_wait4(&ctx).value == -LINUX_ENOSYS);

    end(b, PROCESS_EXITED, 0x142);
    assert(wait_from(g_first, number_a, &status, NO_HANG) == 0);
    /* A bad address does not lose the child */
    assert(wait_from(g_first, -1, (int32_t *)BAD_ADDRESS, 0U) == -LINUX_EFAULT);
    assert(wait_from(g_first, -1, &status, 0U) == number_b && status == 0x4200);
    assert(wait_from(g_first, number_b, &status, 0U) == -LINUX_ECHILD);
    end(a, PROCESS_FAULTED, THREAD_FAULT_SEGV);
    assert(wait_from(g_first, 0, &status, 0U) == number_a && status == 11);
    end(c, PROCESS_TERMINATED, 0);
    assert(wait_from(g_first, number_c, &status, 0U) == number_c && status == 9);
    assert(wait_from(g_first, -1, NULL, NO_HANG) == -LINUX_ECHILD);
}

static void test_usage_of_children(void) {
    reset();
    bh_process_t *child = fork_from(g_first), *grandchild = fork_from(child);
    g_first->ended_usage.faults = 1U;
    child->ended_usage = (sched_usage_t){.faults = 10U, .moves = 2U};
    grandchild->ended_usage.faults = 100U;
    end(grandchild, PROCESS_EXITED, 0);
    assert(wait_from(child, -1, NULL, 0U) > 0);
    sched_usage_t usage;
    linux_family_usage(g_first, &usage);
    assert(usage.faults == 1U && usage.moves == 0U); /* only of those that it waited for */
    end(child, PROCESS_EXITED, 0);
    assert(wait_from(g_first, -1, (int32_t *)BAD_ADDRESS, 0U) == -LINUX_EFAULT);
    linux_family_usage(g_first, &usage);
    assert(usage.faults == 1U);
    assert(wait_from(g_first, -1, NULL, 0U) > 0);
    linux_family_usage(g_first, &usage);
    assert(usage.faults == 111U && usage.moves == 2U);
}

static bh_process_t *g_ends;
static void ends_later(void) {
    end(g_ends, PROCESS_EXITED, 3);
    assert(wait_source_notify(g_ends->exit_source) == 1U);
}
static void taken_by_another_thread(void) {
    const uint32_t before = g_woken;
    end(g_ends, PROCESS_EXITED, 3);
    assert(wait_from(g_first, -1, NULL, 0U) > 0 && g_woken > before);
}

static void test_wait_sleeps(void) {
    reset();
    int32_t status = 0;
    g_ends = fork_from(g_first);
    const long number = linux_program_number(g_ends);
    g_while_waiting = ends_later;
    assert(wait_from(g_first, number, &status, 0U) == number && status == 0x300);
    g_ends = fork_from(g_first);
    g_while_waiting = taken_by_another_thread;
    assert(wait_from(g_first, -1, &status, 0U) == -LINUX_ECHILD);
}

static void nothing(void) {}

static void test_wait_is_interrupted(void) {
    reset();
    int32_t status = 0;
    g_ends = fork_from(g_first);
    g_signal_waits = true;
    g_while_waiting = nothing;
    assert(wait_from(g_first, -1, &status, 0U) == -LINUX_EINTR && g_ends->process_id != 0U);
    /* The signal is the one of the child that ended, so there is a result */
    g_while_waiting = ends_later;
    assert(wait_from(g_first, -1, &status, 0U) > 0 && status == 0x300);
}

static void test_parent_is_told(void) {
    reset();
    int32_t status = 0;
    bh_process_t *child = fork_from(g_first);
    const int32_t number = (int32_t)linux_program_number(child);
    end(child, PROCESS_EXITED, 5);
    linux_family_threads_ended(child);
    assert(g_told_parent == g_first && g_told.number == LINUX_SIGCHLD && g_told.sender == number &&
           g_told.code == LINUX_CLD_EXITED && g_told.status == 5);
    assert(wait_from(g_first, -1, &status, 0U) == number && status == 0x500);

    /* A signal ended it, or a fault that no handler took */
    child = fork_from(g_first);
    end(child, PROCESS_EXITED, linux_status_of_signal(15));
    linux_family_threads_ended(child);
    assert(g_told.code == LINUX_CLD_KILLED && g_told.status == 15);
    assert(wait_from(g_first, -1, &status, 0U) > 0 && status == 15);
    child = fork_from(g_first);
    state(child)->signals.fault = LINUX_SIGFPE;
    end(child, PROCESS_FAULTED, THREAD_FAULT_SEGV);
    linux_family_threads_ended(child);
    assert(g_told.code == LINUX_CLD_KILLED && g_told.status == LINUX_SIGFPE);
    assert(wait_from(g_first, -1, &status, 0U) > 0 && status == LINUX_SIGFPE);

    /* Who ignores its children has none, and the kernel takes them away */
    child = fork_from(g_first);
    end(child, PROCESS_EXITED, 5);
    g_ignores_children = true;
    linux_family_threads_ended(child);
    assert(child->unattended && !child->exit_source);
    assert(wait_from(g_first, -1, &status, 0U) == -LINUX_ECHILD);

    /* The first one has no parent */
    g_told_parent = NULL;
    linux_family_threads_ended(g_first);
    assert(!g_told_parent);
}

static void test_who_belongs(void) {
    reset();
    bh_process_t *child = fork_from(g_first);
    bh_process_t *grandchild = fork_from(child);
    g_programs[5] = (program_t){.in_use = true, .process = {.process_id = 0x999U}};
    state(child)->first_id = 1U; /* of another launcher */
    uint32_t cursor = 0U;
    assert(linux_family_next(grandchild, &cursor) == g_first);
    assert(linux_family_next(grandchild, &cursor) == grandchild);
    assert(!linux_family_next(grandchild, &cursor));
    assert(linux_family_find(g_first, linux_program_number(grandchild)) == grandchild);
    assert(!linux_family_find(g_first, linux_program_number(child)));
    assert(!linux_family_find(g_first, 0x999));
    cursor = 0U;
    assert(!linux_family_next(&g_programs[5].process, &cursor));
}

static void test_programs_without_parent(void) {
    reset();
    bh_process_t *child = fork_from(g_first), *grandchild = fork_from(child);
    bh_process_t *other = fork_from(g_first);
    bh_process_t *stranger = NULL;
    static const trap_frame_t frame = {.sp = 0x7000U};
    assert(process_copy_current(&frame, 0U, NULL, DEMAND_COPY_NOW, &stranger) == K_OK); /* of another launcher */
    stranger->personality_data = calloc(1, sizeof(linux_process_state_t));
    state(stranger)->first_id = stranger->process_id;

    /* A native program on this CPU is none of them */
    bh_process_t *native = NULL;
    assert(process_copy_current(&frame, 0U, NULL, DEMAND_COPY_NOW, &native) == K_OK);
    native->personality.kind = BH_PERSONALITY_NATIVE;
    native->personality_data = (void *)8;

    linux_family_threads_ended(child);
    assert(grandchild->unattended && !grandchild->exit_source && !other->unattended);
    bh_syscall_ctx_t ctx = call_from(grandchild);
    assert(linux_sys_getppid(&ctx).value == 0);
    end(grandchild, PROCESS_EXITED, 0);
    assert(wait_from(g_first, -1, NULL, NO_HANG) == 0); /* the kernel takes it away */

    /* Only the end of the first one ends the others */
    linux_family_end(child);
    assert(program_of(other)->end_calls == 0U);
    linux_family_end(g_first);
    assert(program_of(child)->end_calls == 1U && program_of(grandchild)->end_calls == 1U &&
           program_of(other)->end_calls == 1U && program_of(g_first)->end_calls == 0U);
    assert(child->unattended && !child->exit_source);
    assert(program_of(stranger)->end_calls == 0U && !stranger->unattended);
    assert(program_of(native)->end_calls == 0U && !native->unattended);
    native->personality_data = NULL;
}

static long call(bh_process_t *process, bh_operation_result_t (*function)(bh_syscall_ctx_t *),
                 long a, long b) {
    bh_syscall_ctx_t ctx = call_from(process);
    ctx.regs.arg[0] = (uintptr_t)a;
    ctx.regs.arg[1] = (uintptr_t)b;
    return (long)function(&ctx).value;
}

static void test_groups(void) {
    reset();
    bh_process_t *a = fork_from(g_first), *b = fork_from(g_first), *of_a = fork_from(a);
    const long number_a = linux_program_number(a), number_b = linux_program_number(b);
    const long number_of_a = linux_program_number(of_a);
    assert(call(a, linux_sys_getpgrp, 0, 0) == 0x70 && call(a, linux_sys_getsid, 0, 0) == 0x70);
    assert(call(g_first, linux_sys_getpgid, 0x1234, 0) == -LINUX_ESRCH);

    /* Itself and its children, unless they lead a session or have called execve() */
    assert(call(g_first, linux_sys_setpgid, 0, 0) == -LINUX_EPERM);
    assert(call(g_first, linux_sys_setpgid, number_of_a, 0) == -LINUX_ESRCH);
    assert(call(a, linux_sys_setpgid, 0x70, 0) == -LINUX_ESRCH);
    assert(call(g_first, linux_sys_setpgid, number_a, -1) == -LINUX_EINVAL);
    assert(call(g_first, linux_sys_setpgid, number_a, number_b) == -LINUX_EPERM); /* no group yet */
    assert(call(g_first, linux_sys_setpgid, number_a, 0) == 0);
    assert(call(b, linux_sys_setpgid, 0, number_a) == 0);
    assert(call(g_first, linux_sys_getpgid, number_b, 0) == number_a);
    state(b)->has_replaced = true;
    assert(call(g_first, linux_sys_setpgid, number_b, 0x70) == -LINUX_EACCES);
    assert(call(b, linux_sys_setpgid, 0, 0x70) == 0 && call(b, linux_sys_getpgrp, 0, 0) == 0x70);

    /* wait4() by group */
    assert(wait_from(g_first, 0, NULL, NO_HANG) == 0);
    end(a, PROCESS_EXITED, 0);
    assert(wait_from(g_first, 0, NULL, NO_HANG) == 0);
    assert(wait_from(g_first, INT32_MIN, NULL, NO_HANG) == -LINUX_ESRCH);
    assert(wait_from(g_first, -number_a, NULL, NO_HANG) == number_a);
    assert(wait_from(g_first, -number_a, NULL, NO_HANG) == -LINUX_ECHILD);

    /* Sessions */
    assert(call(b, linux_sys_setsid, 0, 0) == number_b);
    assert(call(b, linux_sys_getsid, 0, 0) == number_b && call(b, linux_sys_getpgrp, 0, 0) == number_b);
    assert(call(b, linux_sys_setsid, 0, 0) == -LINUX_EPERM);
    state(b)->has_replaced = false;
    assert(call(g_first, linux_sys_setpgid, number_b, 0x70) == -LINUX_EPERM);
    assert(call(of_a, linux_sys_setpgid, 0, number_b) == -LINUX_EPERM); /* of another session */
}

static void test_wait_for_changes(void) {
    enum { UNTRACED = 2, CONTINUED = 8 };
    reset();
    int32_t status = 0;
    bh_process_t *child = fork_from(g_first);
    const long number = linux_program_number(child);
    linux_stop_t *stop = &state(child)->signals.stop;
    stop->number = LINUX_SIGTSTP;
    stop->change = LINUX_WAS_STOPPED;
    linux_family_changed(child, LINUX_CLD_STOPPED, LINUX_SIGTSTP);
    assert(g_told_parent == g_first && g_told.code == LINUX_CLD_STOPPED && g_told.sender == number &&
           g_told.status == LINUX_SIGTSTP);
    assert(wait_from(g_first, -1, &status, NO_HANG | CONTINUED) == 0);
    assert(wait_from(g_first, -1, (int32_t *)BAD_ADDRESS, UNTRACED) == -LINUX_EFAULT);
    assert(wait_from(g_first, -1, &status, UNTRACED) == number && status == 0x147F);
    assert(wait_from(g_first, -1, &status, NO_HANG | UNTRACED) == 0); /* once */
    stop->number = 0;
    stop->change = LINUX_WAS_CONTINUED;
    assert(wait_from(g_first, -1, &status, NO_HANG | UNTRACED) == 0);
    assert(wait_from(g_first, -1, &status, CONTINUED) == number && status == 0xFFFF);
    /* The end counts more */
    stop->change = LINUX_WAS_STOPPED;
    end(child, PROCESS_EXITED, 1);
    assert(wait_from(g_first, -1, &status, UNTRACED) == number && status == 0x100);
    /* The first one has no parent that could be told */
    g_told_parent = NULL;
    linux_family_changed(g_first, LINUX_CLD_STOPPED, LINUX_SIGSTOP);
    assert(!g_told_parent);
}

static void test_orphaned_groups(void) {
    reset();
    bh_process_t *shell = fork_from(g_first), *job = fork_from(shell), *part = fork_from(shell);
    const long number = linux_program_number(job);
    assert(call(job, linux_sys_setpgid, 0, 0) == 0 && call(part, linux_sys_setpgid, 0, number) == 0);
    assert(!linux_group_is_orphaned(job) && linux_group_is_orphaned(shell));
    /* The last one that the shell watches decides, and nobody hears of it if none is stopped */
    end(shell, PROCESS_EXITED, 0);
    linux_family_threads_ended(shell);
    assert(linux_group_is_orphaned(job) && g_hung_up == 0U);

    reset();
    shell = fork_from(g_first);
    job = fork_from(shell);
    part = fork_from(shell);
    assert(call(job, linux_sys_setpgid, 0, 0) == 0);
    assert(call(part, linux_sys_setpgid, 0, linux_program_number(job)) == 0);
    state(part)->signals.stop.number = LINUX_SIGSTOP;
    end(shell, PROCESS_EXITED, 0);
    linux_family_threads_ended(shell);
    assert(g_hung_up == 2U && g_continued == 2U);

    /* The program that ends is itself the one that was watched */
    reset();
    job = fork_from(g_first);
    assert(call(job, linux_sys_setpgid, 0, 0) == 0);
    part = fork_from(job);
    state(part)->signals.stop.number = LINUX_SIGSTOP;
    assert(!linux_group_is_orphaned(part));
    end(job, PROCESS_EXITED, 0);
    linux_family_threads_ended(job);
    assert(g_hung_up == 1U && g_continued == 1U);
}

int main(void) {
    test_fork();
    test_fork_that_fails();
    test_wait();
    test_wait_sleeps();
    test_wait_is_interrupted();
    test_parent_is_told();
    test_who_belongs();
    test_usage_of_children();
    test_programs_without_parent();
    test_groups();
    test_wait_for_changes();
    test_orphaned_groups();
    reset();
    printf("test_linux_family passed\n");
    return 0;
}
