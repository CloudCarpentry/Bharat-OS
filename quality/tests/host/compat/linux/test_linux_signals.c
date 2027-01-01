/* Signals of the Linux layer: who gets one, what it does, and what a handler finds and may
 * change. The CPU specific part is tested with the frames of the CPU that runs this test. */
#undef NDEBUG
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "linux_compat.h"
#include "linux_errno.h"
#include "linux_family.h"
#include "linux_group.h"
#include "linux_signal.h"
#include "linux_signal_frame.h"
#include "linux_thread.h"
#include "mm/aspace.h"
#include "mm/vm_mapping.h"
#include "process/user_thread.h"
#include "syscall/usercopy.h"
#include "trap/user_registers.h"
#include "../../mm/aspace_change_stub.h"

#define SIGNAL_USR1 10
#define SIGNAL_USR2 12
#define SIGNAL_TERM 15
#define SIGNAL_STOP 19
#define SIGNAL_TSTP 20
#define BAD_ADDRESS ((uintptr_t)8U)
#define MASK_SIZE 8U
#define PROGRAMS 3U /* the last one is of another launcher */
#define THREADS 3U  /* of each */
#define THIRD 2U

static linux_process_state_t g_states[PROGRAMS];
static bh_process_t g_programs[PROGRAMS];
static bh_thread_t g_threads[PROGRAMS][THREADS];
static bh_process_t *const g_program = &g_programs[0];
static bh_thread_t *const g_main = &g_threads[0][0], *const g_other = &g_threads[0][1];
static bh_thread_t *g_current;
static uint8_t g_stack[16384] __attribute__((aligned(64)));
static uint8_t g_own_stack[8192] __attribute__((aligned(64)));
static trap_frame_t g_frame;

static bh_thread_t *g_notified; /* the last one */
static bh_process_t *g_ended; /* another program that the signal ended */
static int32_t g_end_status;
static uint32_t g_threads_ended;
static jmp_buf g_after_end;
static uint64_t g_now;
static void (*g_while_waiting)(void);
static void (*g_on_the_way_home)(void);
static kstatus_t g_home_answers;
static uint32_t g_faults_raised;
static bool g_region_found, g_refuse_registers, g_is_orphaned;
static int g_change_told; /* CLD_STOPPED or CLD_CONTINUED, or 0 */
static int32_t g_change_status;
static uint8_t g_vectors[ARCH_EXT_USER_BYTES];

/* --- The kernel --- */
bh_status_t bh_copy_from_user(void *to, const void *from, size_t size) {
    if ((uintptr_t)from < PAGE_SIZE) return BH_ERR_FAULT;
    memcpy(to, from, size);
    return BH_OK;
}
bh_status_t bh_copy_to_user(void *to, const void *from, size_t size) {
    if ((uintptr_t)to < PAGE_SIZE) return BH_ERR_FAULT;
    memcpy(to, from, size);
    return BH_OK;
}
void arch_cpu_relax(void) {}
bh_thread_t *sched_current_thread(void) { return g_current; }
bh_process_t *sched_current_process(void) { return g_current->process; }
kstatus_t sched_begin_kernel_work(void) {
    void (*const change)(void) = g_on_the_way_home;
    g_on_the_way_home = NULL;
    if (change) change();
    return g_home_answers;
}
uint64_t bh_ktime_now(void) { return g_now; }
void thread_notify(bh_thread_t *thread) {
    thread->notice = true;
    g_notified = thread;
}
bh_thread_t *process_next_thread(uint64_t process_id, uint32_t *cursor) {
    for (uint32_t i = 0U; i < PROGRAMS; ++i)
        if (g_programs[i].process_id == process_id)
            return *cursor < THREADS ? &g_threads[i][(*cursor)++] : NULL;
    return NULL;
}
void process_record_end(bh_process_t *process, process_end_reason_t reason, int32_t status) {
    assert(reason == PROCESS_EXITED);
    g_ended = process;
    g_end_status = status;
}
kstatus_t process_end_threads(bh_process_t *process) {
    assert(process == g_ended);
    ++g_threads_ended;
    return K_OK;
}
void user_process_exit(bh_process_t *process, int32_t status) {
    assert(process == g_current->process);
    g_end_status = status;
    longjmp(g_after_end, 1);
}
kstatus_t thread_raise_fault(bh_thread_t *thread, thread_fault_t fault) {
    assert(thread == g_current && fault == THREAD_FAULT_SEGV && g_home_answers != K_OK);
    ++g_faults_raised;
    return K_OK;
}
vm_region_t *aspace_lookup_region(address_space_t *space, uintptr_t address) {
    static vm_region_t region;
    (void)space; (void)address;
    return g_region_found ? &region : NULL;
}
static uint8_t g_page[PAGE_SIZE];
static uint32_t g_page_protection;
kstatus_t vm_find_free_range(address_space_t *space, size_t length, uintptr_t *out) {
    (void)space;
    assert(length == PAGE_SIZE);
    *out = (uintptr_t)g_page;
    return K_OK;
}
kstatus_t vm_map_region(address_space_t *space, const vm_map_request_t *request, uintptr_t *out) {
    (void)space;
    *out = request->hint;
    return K_OK;
}
kstatus_t vm_unmap_region(address_space_t *space, uintptr_t address, size_t length) {
    (void)space; (void)address; (void)length;
    return K_OK;
}
kstatus_t vm_protect_region(address_space_t *space, uintptr_t address, size_t length,
                            uint32_t protection) {
    (void)space;
    assert(address == (uintptr_t)g_page && length == PAGE_SIZE);
    g_page_protection = protection;
    return K_OK;
}
void wait_set_begin(wait_set_t *set, wait_entry_t *entries, uint32_t room) {
    (void)set; (void)entries;
    assert(room <= 1U);
}
kstatus_t wait_set_add(wait_set_t *set, wait_source_t *source) {
    (void)set;
    assert(source == &g_states[0].signals.stop.resumed);
    return K_OK;
}
static uint32_t g_resumed;
uint32_t wait_source_notify(wait_source_t *source) {
    (void)source;
    return ++g_resumed;
}
process_end_reason_t process_ended_by(const bh_process_t *process, int32_t *status) {
    *status = 0;
    return process == g_ended ? PROCESS_EXITED : PROCESS_RUNS;
}
kstatus_t wait_set_finish(wait_set_t *set, uint64_t until) {
    (void)set;
    if (g_while_waiting) {
        void (*const change)(void) = g_while_waiting;
        g_while_waiting = NULL;
        change();
        return K_ERR_INTERRUPTED;
    }
    assert(until != WAIT_NO_END); /* or it would never end */
    g_now = until;
    return K_ERR_TIMEOUT;
}

/* The CPU: the first register is the one of the result */
#if defined(__x86_64__)
#define VECTOR_BYTES 832U
#define FIRST_ARGUMENT 1U
#elif defined(__aarch64__)
#define VECTOR_BYTES 528U
#define FIRST_ARGUMENT 0U
#else
#error "Add the frames of this CPU"
#endif
size_t arch_ext_state_read_user(void *buffer) {
    memcpy(buffer, g_vectors, VECTOR_BYTES);
    return VECTOR_BYTES;
}
void arch_ext_state_write_user(void *buffer, size_t size) {
    assert(size == VECTOR_BYTES);
    memcpy(g_vectors, buffer, size);
}
uintptr_t arch_trap_get_syscall_return(const trap_frame_t *frame) { return frame->gpr[0]; }
void arch_trap_repeat_syscall(trap_frame_t *frame, uintptr_t value) {
    frame->gpr[0] = value;
    frame->pc -= 2U;
}
bool arch_trap_accept_registers(trap_frame_t *frame) {
    return !g_refuse_registers && (frame->pc >> 47) == 0U;
}

/* --- The rest of the Linux layer --- */
linux_process_state_t *linux_get_or_create_process_state(struct bh_process *process) {
    return process->personality_data;
}
long linux_program_number(const bh_process_t *process) { return (long)process->process_id; }
long linux_thread_number(const bh_thread_t *thread) { return (long)thread->thread_id; }
bh_process_t *linux_family_next(const bh_process_t *member, uint32_t *cursor) {
    assert(member != &g_programs[2]);
    return *cursor < 2U ? &g_programs[(*cursor)++] : NULL;
}
bh_process_t *linux_family_find(const bh_process_t *member, long number) {
    uint32_t cursor = 0U;
    bh_process_t *process;
    while ((process = linux_family_next(member, &cursor)) != NULL)
        if (linux_program_number(process) == number) return process;
    return NULL;
}
long linux_read_time(const bh_syscall_ctx_t *ctx, uintptr_t address, uint64_t *ns) {
    (void)ctx;
    *ns = *(const uint64_t *)address;
    return 0;
}

long linux_group_number(const bh_process_t *process) {
    return ((linux_process_state_t *)process->personality_data)->group;
}
bool linux_group_is_orphaned(const bh_process_t *member) { (void)member; return g_is_orphaned; }
void linux_family_changed(const bh_process_t *child, int code, int32_t status) {
    assert(child == g_program);
    g_change_told = code;
    g_change_status = status;
}

/* --- Helpers --- */
#define HANDLER 0x401000U
#define RESTORER 0x402000U
#define PLACE 0x400100U

static void reset(void) {
    memset(g_states, 0, sizeof(g_states));
    memset(g_programs, 0, sizeof(g_programs));
    memset(g_threads, 0, sizeof(g_threads));
    memset(&g_frame, 0, sizeof(g_frame));
    memset(g_page, 0, sizeof(g_page));
    for (uint32_t i = 0U; i < PROGRAMS; ++i) {
        g_programs[i].process_id = 100U * (i + 1U);
        g_programs[i].first_thread_id = 100U * (i + 1U);
        g_programs[i].personality_data = &g_states[i];
        for (uint32_t j = 0U; j < THREADS; ++j) {
            g_threads[i][j].process = &g_programs[i];
            g_threads[i][j].thread_id = 100U * (i + 1U) + j;
        }
        g_threads[i][THIRD].personality_data[LINUX_THREAD_STATE] = LINUX_THREAD_LEAVES; /* most tests need two */
    }
    for (uint32_t i = 0U; i < sizeof(g_vectors); ++i) g_vectors[i] = (uint8_t)(i * 7U);
    for (uint32_t i = 0U; i < 31U; ++i) g_frame.gpr[i] = 1000U + i;
    g_frame.pc = PLACE;
    g_frame.sp = (uintptr_t)g_stack + sizeof(g_stack) - 512U;
    g_current = g_main;
    g_notified = NULL;
    g_ended = NULL;
    g_end_status = 0;
    g_threads_ended = 0U;
    g_now = 0U;
    g_while_waiting = NULL;
    g_region_found = g_refuse_registers = g_is_orphaned = false;
    g_on_the_way_home = NULL;
    g_home_answers = K_OK;
    g_faults_raised = g_resumed = 0U;
    g_change_told = 0;
}

static long call(bh_operation_result_t (*function)(bh_syscall_ctx_t *), uintptr_t a, uintptr_t b,
                 uintptr_t c, uintptr_t d) {
    bh_syscall_ctx_t ctx = {.thread = g_current, .process = g_current->process, .frame = &g_frame,
                            .regs.arg = {a, b, c, d}};
    return (long)function(&ctx).value;
}

typedef struct {
    uintptr_t handler, flags, restorer;
    uint64_t mask;
} action_t;

static void set_action(int signal, uintptr_t handler, uintptr_t flags, uint64_t mask) {
    const action_t action = {handler, flags | LINUX_SA_RESTORER, RESTORER, mask};
    assert(call(linux_sys_rt_sigaction, (uintptr_t)signal, (uintptr_t)&action, 0U, MASK_SIZE) == 0);
}

static uint64_t bit(int signal) { return linux_signal_bit(signal); }
static uint64_t *mask_of(bh_thread_t *thread) {
    return &thread->personality_data[LINUX_THREAD_SIGNAL_MASK];
}

static long send(bh_process_t *process, bh_thread_t *thread, int signal) {
    const linux_signal_info_t info = {.number = signal, .code = LINUX_SI_USER, .sender = 200};
    g_notified = NULL;
    return linux_signal_send(process, thread, &info);
}

/* The status with which the current program ends in it, or 1000 */
static int32_t ends_in(void (*function)(void)) {
    if (setjmp(g_after_end) != 0) return g_end_status;
    function();
    return 1000;
}

static void return_to_program(void) { linux_before_user_return(g_current, &g_frame); }
static bool in_handler(int signal) {
    return g_frame.pc == HANDLER && g_frame.gpr[FIRST_ARGUMENT] == (uintptr_t)signal;
}
static void leave_handler(void) {
#if defined(__x86_64__)
    g_frame.sp += 8U; /* RET */
#endif
    g_frame.gpr[0] = (uintptr_t)call(linux_sys_rt_sigreturn, 0U, 0U, 0U, 0U);
}

/* --- The tests --- */
static void test_who_takes_it(void) {
    reset();
    set_action(SIGNAL_USR1, HANDLER, 0U, 0U);
    /* The first thread if it can, although the other one could too */
    assert(send(g_program, NULL, SIGNAL_USR1) == 0 && g_notified == g_main);
    reset();
    set_action(SIGNAL_USR1, HANDLER, 0U, 0U);
    *mask_of(g_main) = bit(SIGNAL_USR1);
    assert(send(g_program, NULL, SIGNAL_USR1) == 0 && g_notified == g_other);
    /* One that ends takes none, and then it waits for the program */
    reset();
    set_action(SIGNAL_USR1, HANDLER, 0U, 0U);
    *mask_of(g_main) = bit(SIGNAL_USR1);
    g_other->personality_data[LINUX_THREAD_STATE] = LINUX_THREAD_LEAVES;
    assert(send(g_program, NULL, SIGNAL_USR1) == 0 && !g_notified);
    uint64_t pending = 0U;
    assert(call(linux_sys_rt_sigpending, (uintptr_t)&pending, MASK_SIZE, 0U, 0U) == 0);
    assert(pending == bit(SIGNAL_USR1));
    /* Unblocking it has the thread look before it returns */
    uint64_t none = 0U;
    assert(call(linux_sys_rt_sigprocmask, 2U, (uintptr_t)&none, 0U, MASK_SIZE) == 0);
    assert(g_main->notice);
    /* One for a thread waits for that thread only */
    reset();
    set_action(SIGNAL_USR1, HANDLER, 0U, 0U);
    *mask_of(g_other) = bit(SIGNAL_USR1);
    assert(send(g_program, g_other, SIGNAL_USR1) == 0 && !g_notified);
    return_to_program();
    assert(g_frame.pc == PLACE);
    /* A thread that ends passes on what waits for the program */
    reset();
    set_action(SIGNAL_USR1, HANDLER, 0U, 0U);
    assert(send(g_program, NULL, SIGNAL_USR1) == 0 && g_notified == g_main);
    g_notified = NULL;
    g_main->personality_data[LINUX_THREAD_STATE] = LINUX_THREAD_LEAVES;
    linux_signals_thread_ends(g_program, g_main->thread_id);
    assert(g_notified == g_other);
}

static void send_term_to_self(void) { (void)send(g_program, NULL, SIGNAL_TERM); }
static void send_usr1_to_self(void) { (void)send(g_program, NULL, SIGNAL_USR1); }

static void test_without_handler(void) {
    /* The sender ends the program, whatever its threads do */
    reset();
    assert(send(&g_programs[1], NULL, SIGNAL_TERM) == 0);
    assert(g_ended == &g_programs[1] && g_end_status == -SIGNAL_TERM && g_threads_ended == 1U);
    reset();
    assert(ends_in(send_term_to_self) == -SIGNAL_TERM && !g_ended);
    /* Blocked by all threads: it waits. SIGKILL cannot be blocked. */
    reset();
    const uint64_t all = UINT64_MAX;
    assert(call(linux_sys_rt_sigprocmask, 0U, (uintptr_t)&all, 0U, MASK_SIZE) == 0);
    assert(*mask_of(g_main) == ~(bit(LINUX_SIGKILL) | bit(SIGNAL_STOP)));
    *mask_of(g_other) = *mask_of(g_main);
    g_current = &g_threads[1][0];
    assert(send(g_program, NULL, SIGNAL_TERM) == 0 && !g_ended);
    assert(send(g_program, NULL, LINUX_SIGKILL) == 0 && g_ended == g_program);
    assert(g_end_status == -LINUX_SIGKILL);
    g_current = g_main;
    *mask_of(g_main) = 0U;
    assert(ends_in(return_to_program) == -LINUX_SIGKILL); /* which comes first */

    /* Nothing happens with these */
    reset();
    assert(send(&g_programs[1], NULL, LINUX_SIGCHLD) == 0 && !g_notified && !g_ended);
    assert(send(&g_programs[1], NULL, LINUX_SIGWINCH) == 0 && !g_notified && !g_ended);
    assert(g_states[1].signals.pending == 0U);
}

static const linux_stop_t *stop_state(void) { return &g_states[0].signals.stop; }
static bool is_stopped(const bh_thread_t *thread) {
    return thread->personality_data[LINUX_THREAD_STATE] == LINUX_THREAD_STOPPED;
}

static void goes_on(void) {
    assert(is_stopped(g_main) && is_stopped(g_other) && stop_state()->is_complete);
    assert(g_change_told == LINUX_CLD_STOPPED && g_change_status == SIGNAL_STOP);
    assert(stop_state()->change == LINUX_WAS_STOPPED);
    /* Other signals wait, also one that ends the program, and one that stops it again */
    g_current = &g_threads[1][0];
    assert(send(g_program, NULL, SIGNAL_USR1) == 0 && !g_notified);
    assert(send(g_program, NULL, SIGNAL_TERM) == 0 && !g_notified && !g_ended);
    assert(send(g_program, NULL, SIGNAL_STOP) == 0 && !g_notified);
    assert(send(g_program, NULL, LINUX_SIGCONT) == 0 && !g_notified && g_resumed == 1U);
    g_current = g_other;
    assert(g_change_told == LINUX_CLD_CONTINUED && g_change_status == LINUX_SIGCONT);
    assert(stop_state()->number == 0 && stop_state()->change == LINUX_WAS_CONTINUED);
    assert(g_states[0].signals.pending == (bit(SIGNAL_USR1) | bit(SIGNAL_TERM)));
}
static void other_stops_too(void) {
    /* The parent does not hear of it before all have stopped */
    assert(is_stopped(g_main) && !g_main->notice && g_notified == g_other && g_other->notice);
    assert(!g_change_told && !stop_state()->is_complete);
    g_while_waiting = goes_on;
    g_current = g_other;
    assert(linux_signal_waits()); /* so what it waits for ends */
    linux_before_user_return(g_other, &g_frame);
    assert(in_handler(SIGNAL_USR1) && !is_stopped(g_other));
    g_current = g_main;
}

static void test_stop(void) {
    reset();
    set_action(SIGNAL_USR1, HANDLER, 0U, 0U);
    assert(send(g_program, NULL, SIGNAL_STOP) == 0 && g_notified == g_main && !g_ended);
    g_while_waiting = other_stops_too;
    assert(ends_in(return_to_program) == -SIGNAL_TERM && !is_stopped(g_main));

    /* One with a handler stops nothing */
    reset();
    set_action(SIGNAL_TSTP, HANDLER, 0U, 0U);
    assert(send(g_program, NULL, SIGNAL_TSTP) == 0 && g_notified == g_main);
    return_to_program();
    assert(in_handler(SIGNAL_TSTP) && !linux_stop_is_due(stop_state()));
}

static void cont_arrives(void) { assert(send(g_program, NULL, LINUX_SIGCONT) == 0); }
static void kill_arrives(void) {
    g_current = &g_threads[1][0];
    assert(send(g_program, NULL, LINUX_SIGKILL) == 0 && g_ended == g_program);
    /* Too late, and the parent hears only of the end */
    g_change_told = 0;
    assert(send(g_program, NULL, LINUX_SIGCONT) == 0 && !g_change_told);
    g_current = g_main;
}
static void other_leaves(void) {
    assert(is_stopped(g_main) && !g_change_told);
    g_other->personality_data[LINUX_THREAD_STATE] = LINUX_THREAD_LEAVES;
    linux_signals_thread_ends(g_program, g_other->thread_id);
    assert(g_change_told == LINUX_CLD_STOPPED);
    cont_arrives();
}
static void new_thread_is_told(void) {
    /* It was made by a thread that had not stopped yet */
    g_other->personality_data[LINUX_THREAD_STATE] = LINUX_THREAD_RUNS;
    g_notified = NULL;
    linux_stop_without(g_program, &g_states[0].signals.stop);
    assert(g_notified == g_other && !g_change_told);
    cont_arrives();
    assert(!g_change_told); /* nobody heard of the stop */
}

static void test_stop_and_go_on(void) {
    /* Each drops the other one while it waits */
    reset();
    *mask_of(g_main) = *mask_of(g_other) = bit(SIGNAL_TSTP) | bit(LINUX_SIGCONT);
    assert(send(g_program, g_other, SIGNAL_TSTP) == 0 && send(g_program, NULL, SIGNAL_TSTP) == 0);
    assert(g_states[0].signals.pending == bit(SIGNAL_TSTP));
    assert(send(g_program, NULL, LINUX_SIGCONT) == 0);
    assert(g_states[0].signals.pending == bit(LINUX_SIGCONT) &&
           g_other->personality_data[LINUX_THREAD_PENDING] == 0U);
    assert(send(g_program, NULL, SIGNAL_TSTP) == 0 &&
           g_states[0].signals.pending == bit(SIGNAL_TSTP));

    /* SIGCONT comes while the thread goes home */
    reset();
    assert(send(g_program, NULL, SIGNAL_STOP) == 0);
    g_on_the_way_home = cont_arrives;
    return_to_program();
    assert(!is_stopped(g_main) && !linux_stop_is_due(stop_state()) && !g_change_told);

    /* Nobody would continue it */
    reset();
    g_is_orphaned = true;
    assert(send(g_program, NULL, SIGNAL_TSTP) == 0);
    return_to_program();
    assert(!g_change_told && !linux_stop_is_due(stop_state()));
    assert(send(g_program, NULL, SIGNAL_STOP) == 0);
    g_while_waiting = kill_arrives;
    /* The kernel would end the thread in its wait. Here it is as if SIGCONT had come. */
    assert(ends_in(return_to_program) == -LINUX_SIGKILL);

    reset();
    assert(send(g_program, NULL, SIGNAL_STOP) == 0);
    g_while_waiting = other_leaves;
    return_to_program();
    assert(!is_stopped(g_main));
    reset();
    g_other->personality_data[LINUX_THREAD_STATE] = LINUX_THREAD_LEAVES;
    assert(send(g_program, NULL, SIGNAL_STOP) == 0);
    g_other->personality_data[LINUX_THREAD_STATE] = LINUX_THREAD_RUNS;
    g_while_waiting = new_thread_is_told;
    return_to_program();

    /* execve() by a thread of a program that is being stopped */
    reset();
    bh_thread_t next = {.process = g_program, .thread_id = 150U};
    g_states[0].signals.stop.number = SIGNAL_STOP;
    linux_signals_replace_thread(&next);
    assert(next.notice);

    /* The home CPU does not answer */
    reset();
    assert(send(g_program, NULL, SIGNAL_STOP) == 0);
    g_home_answers = K_ERR_TIMEOUT;
    return_to_program();
    assert(g_faults_raised == 1U && !is_stopped(g_main));
}

static void test_ignored(void) {
    reset();
    set_action(SIGNAL_USR1, LINUX_SIG_IGN, 0U, 0U);
    assert(send(g_program, NULL, SIGNAL_USR1) == 0 && !g_notified);
    assert(g_states[0].signals.pending == 0U);
    /* While it is blocked the program may still change its mind */
    *mask_of(g_main) = *mask_of(g_other) = bit(SIGNAL_USR1);
    assert(send(g_program, NULL, SIGNAL_USR1) == 0 && send(g_program, g_other, SIGNAL_USR1) == 0);
    assert(g_states[0].signals.pending == bit(SIGNAL_USR1));
    set_action(SIGNAL_USR1, LINUX_SIG_IGN, 0U, 0U); /* which drops them */
    assert(g_states[0].signals.pending == 0U &&
           g_other->personality_data[LINUX_THREAD_PENDING] == 0U);
    for (uint32_t i = 0U; i < LINUX_SIGNAL_QUEUE; ++i)
        assert(g_states[0].signals.queue[i].number == 0);
}

static void test_queue(void) {
    reset();
    const int first = LINUX_SIGNAL_REALTIME + 2;
    uint64_t wanted = bit(first) | bit(SIGNAL_USR1);
    *mask_of(g_main) = *mask_of(g_other) = wanted;
    linux_signal_info_t info = {.number = first, .code = LINUX_SI_QUEUE};
    for (uint32_t i = 0U; i < LINUX_SIGNAL_QUEUE; ++i) {
        info.value = i;
        assert(linux_signal_send(g_program, NULL, &info) == 0);
    }
    assert(linux_signal_send(g_program, NULL, &info) == -LINUX_EAGAIN);
    /* Others arrive once, without what there is to say */
    assert(send(g_program, NULL, SIGNAL_USR1) == 0 && send(g_program, NULL, SIGNAL_USR1) == 0);
    uint8_t given[LINUX_SIGINFO_BYTES];
    uint64_t length = 0U;
    linux_signal_info_t got;
    assert(call(linux_sys_rt_sigtimedwait, (uintptr_t)&wanted, (uintptr_t)given,
                (uintptr_t)&length, MASK_SIZE) == SIGNAL_USR1);
    linux_siginfo_read(given, &got);
    assert(got.number == SIGNAL_USR1 && got.sender == 0);
    for (uint32_t i = 0U; i < LINUX_SIGNAL_QUEUE; ++i) {
        assert(call(linux_sys_rt_sigtimedwait, (uintptr_t)&wanted, (uintptr_t)given,
                    (uintptr_t)&length, MASK_SIZE) == first);
        linux_siginfo_read(given, &got);
        assert(got.value == i && got.code == LINUX_SI_QUEUE);
    }
    assert(call(linux_sys_rt_sigtimedwait, (uintptr_t)&wanted, 0U, (uintptr_t)&length,
                MASK_SIZE) == -LINUX_EAGAIN);
}

static uint32_t used_places(void) {
    uint32_t used = 0U;
    for (uint32_t i = 0U; i < LINUX_SIGNAL_QUEUE; ++i)
        if (g_states[0].signals.queue[i].number != 0) ++used;
    return used;
}

/* What waited for a thread goes with it, or 32 such threads would use up the queue */
static void test_queue_after_threads(void) {
    reset();
    const int signal = LINUX_SIGNAL_REALTIME + 2;
    *mask_of(g_main) = *mask_of(g_other) = bit(signal);
    assert(send(g_program, NULL, signal) == 0 && send(g_program, g_main, signal) == 0);
    for (uint32_t i = 0U; i < 3U * LINUX_SIGNAL_QUEUE; ++i) {
        g_other->thread_id = 1000U + i;
        g_other->personality_data[LINUX_THREAD_PENDING] = 0U;
        g_other->personality_data[LINUX_THREAD_STATE] = LINUX_THREAD_RUNS;
        assert(send(g_program, g_other, signal) == 0 && send(g_program, g_other, signal) == 0);
        g_other->personality_data[LINUX_THREAD_STATE] = LINUX_THREAD_LEAVES;
        linux_signals_thread_ends(g_program, g_other->thread_id);
        assert(used_places() == 2U); /* those for the program and for the first thread stay */
    }
    /* execve(): the kernel ends the other threads, which do not call the Linux layer any more */
    for (uint32_t i = 0U; i < 3U * LINUX_SIGNAL_QUEUE; ++i) {
        g_other->thread_id = 2000U + i;
        g_other->personality_data[LINUX_THREAD_PENDING] = 0U;
        g_other->personality_data[LINUX_THREAD_STATE] = LINUX_THREAD_RUNS;
        assert(send(g_program, g_other, signal) == 0);
        bh_thread_t next = {.process = g_program, .thread_id = 3000U + i};
        linux_signals_replace_thread(&next);
        assert(used_places() == 2U);
        assert(next.personality_data[LINUX_THREAD_PENDING] == bit(signal));
        *g_main = next;
    }
}

/* A thread that was told of a signal for the program, and then does not take it */
static void test_passed_on(void) {
    const uint64_t both = bit(SIGNAL_USR1) | bit(SIGNAL_USR2);
    reset();
    set_action(SIGNAL_USR1, HANDLER, 0U, 0U);
    set_action(SIGNAL_USR2, HANDLER, 0U, 0U);
    /* It blocks the signal */
    assert(send(g_program, NULL, SIGNAL_USR1) == 0 && g_notified == g_main);
    g_notified = NULL;
    uint64_t mask = bit(SIGNAL_USR1);
    assert(call(linux_sys_rt_sigprocmask, 0U, (uintptr_t)&mask, 0U, MASK_SIZE) == 0);
    assert(g_notified == g_other && g_other->notice);
    /* Again: it does not take it from the other one, and nobody is told twice */
    g_notified = NULL;
    assert(call(linux_sys_rt_sigprocmask, 0U, (uintptr_t)&mask, 0U, MASK_SIZE) == 0);
    assert(!g_notified);
    return_to_program();
    assert(g_frame.pc == PLACE);
    g_current = g_other;
    return_to_program();
    assert(in_handler(SIGNAL_USR1) && g_states[0].signals.pending == 0U);

    /* The mask of a handler blocks another one that waits as well */
    reset();
    set_action(SIGNAL_USR1, HANDLER, 0U, bit(SIGNAL_USR2));
    set_action(SIGNAL_USR2, HANDLER, 0U, 0U);
    *mask_of(g_other) = both;
    assert(send(g_program, NULL, SIGNAL_USR1) == 0);
    g_notified = NULL;
    assert(send(g_program, NULL, SIGNAL_USR2) == 0 && g_notified == g_main);
    *mask_of(g_other) = 0U;
    g_notified = NULL;
    return_to_program();
    assert(in_handler(SIGNAL_USR1) && g_notified == g_other);

    /* Nor does one for a thread go to another one */
    reset();
    set_action(SIGNAL_USR1, HANDLER, 0U, 0U);
    assert(send(g_program, g_main, SIGNAL_USR1) == 0);
    g_notified = NULL;
    assert(call(linux_sys_rt_sigprocmask, 0U, (uintptr_t)&mask, 0U, MASK_SIZE) == 0);
    assert(!g_notified);

    /* Each signal that is left has a taker of its own when a thread ends */
    bh_thread_t *const third = &g_threads[0][THIRD];
    reset();
    third->personality_data[LINUX_THREAD_STATE] = LINUX_THREAD_RUNS;
    set_action(SIGNAL_USR1, HANDLER, 0U, 0U);
    set_action(SIGNAL_USR2, HANDLER, 0U, 0U);
    *mask_of(g_other) = bit(SIGNAL_USR2);
    *mask_of(third) = bit(SIGNAL_USR1);
    assert(send(g_program, NULL, SIGNAL_USR1) == 0);
    g_notified = NULL;
    assert(send(g_program, NULL, SIGNAL_USR2) == 0);
    assert(!g_other->notice && !third->notice);
    g_main->personality_data[LINUX_THREAD_STATE] = LINUX_THREAD_LEAVES;
    linux_signals_thread_ends(g_program, g_main->thread_id);
    assert(g_other->notice && third->notice);

    /* One that awaits two gets one. The other one is for who takes it. */
    reset();
    set_action(SIGNAL_USR1, HANDLER, 0U, 0U);
    set_action(SIGNAL_USR2, HANDLER, 0U, 0U);
    *mask_of(g_main) = *mask_of(third) = both;
    *mask_of(g_other) = both;
    assert(send(g_program, NULL, SIGNAL_USR1) == 0 && send(g_program, NULL, SIGNAL_USR2) == 0);
    *mask_of(g_other) = 0U;
    g_main->personality_data[LINUX_THREAD_AWAITED] = both;
    uint64_t wanted = both;
    assert(call(linux_sys_rt_sigtimedwait, (uintptr_t)&wanted, 0U, 0U, MASK_SIZE) == SIGNAL_USR1);
    assert(g_notified == g_other);

    /* A thread that leaves gets nothing any more, so nothing is left behind for it */
    reset();
    g_other->personality_data[LINUX_THREAD_STATE] = LINUX_THREAD_LEAVES;
    assert(send(g_program, g_other, LINUX_SIGNAL_REALTIME) == 0 && !g_notified);
    assert(used_places() == 0U && g_other->personality_data[LINUX_THREAD_PENDING] == 0U);
}

static void awaited_arrives(void) {
    assert(send(g_program, NULL, SIGNAL_USR1) == 0 && g_notified == g_other && !g_ended);
}
static void another_arrives(void) {
    assert(send(g_program, g_other, SIGNAL_USR2) == 0 && g_notified == g_other);
}

static void test_await(void) {
    reset();
    uint64_t wanted = bit(SIGNAL_USR1);
    set_action(SIGNAL_USR2, HANDLER, 0U, 0U);
    *mask_of(g_main) = *mask_of(g_other) = wanted;
    g_current = g_other;
    /* It goes to the thread that awaits it, and ends nobody */
    g_while_waiting = awaited_arrives;
    assert(call(linux_sys_rt_sigtimedwait, (uintptr_t)&wanted, 0U, 0U, MASK_SIZE) == SIGNAL_USR1);
    assert(g_other->personality_data[LINUX_THREAD_AWAITED] == 0U);
    g_while_waiting = another_arrives;
    assert(call(linux_sys_rt_sigtimedwait, (uintptr_t)&wanted, 0U, 0U, MASK_SIZE) == -LINUX_EINTR);
    assert(g_other->personality_data[LINUX_THREAD_AWAITED] == 0U);
    uint64_t length = 500U;
    reset();
    assert(call(linux_sys_rt_sigtimedwait, (uintptr_t)&wanted, 0U, (uintptr_t)&length,
                MASK_SIZE) == -LINUX_EAGAIN && g_now == 500U);
    assert(call(linux_sys_rt_sigtimedwait, (uintptr_t)&wanted, 0U, 0U, 4U) == -LINUX_EINVAL);
}

static void test_handler(void) {
    reset();
    set_action(SIGNAL_USR1, HANDLER, LINUX_SA_SIGINFO, bit(SIGNAL_USR2));
    *mask_of(g_main) = bit(SIGNAL_TERM);
    const trap_frame_t before = g_frame;
    uint8_t vectors[sizeof(g_vectors)];
#if defined(__x86_64__)
    /* The CPU does not use these. Programs find there how much was saved. */
    memset(g_vectors + 464U, 0, 48U);
#endif
    memcpy(vectors, g_vectors, sizeof(vectors));
    assert(send(g_program, NULL, SIGNAL_USR1) == 0);
    return_to_program();
    assert(in_handler(SIGNAL_USR1) && g_frame.sp < before.sp && !g_main->notice);
    assert(*mask_of(g_main) == (bit(SIGNAL_TERM) | bit(SIGNAL_USR1) | bit(SIGNAL_USR2)));
    linux_signal_info_t got;
    linux_siginfo_read((const uint8_t *)g_frame.gpr[FIRST_ARGUMENT + 1U], &got);
    assert(got.number == SIGNAL_USR1 && got.code == LINUX_SI_USER && got.sender == 200);

    /* The handler uses all registers */
    const uintptr_t sp = g_frame.sp;
    memset(g_frame.gpr, 0xAA, sizeof(g_frame.gpr));
    memset(g_vectors, 0xBB, sizeof(g_vectors));
    g_frame.sp = sp;
    leave_handler();
#if defined(__x86_64__)
    memset(g_vectors + 464U, 0, 48U);
#endif
    assert(memcmp(g_vectors, vectors, VECTOR_BYTES) == 0);
    assert(g_frame.pc == before.pc && g_frame.sp == before.sp);
#if defined(__x86_64__)
    const uint32_t registers = 15U;
#else
    const uint32_t registers = 31U;
#endif
    assert(memcmp(g_frame.gpr, before.gpr, registers * sizeof(uintptr_t)) == 0);
    assert(*mask_of(g_main) == bit(SIGNAL_TERM));

    /* Flags: the signal is not blocked, and the handler runs only once */
    set_action(SIGNAL_USR1, HANDLER, LINUX_SA_NODEFER | LINUX_SA_RESETHAND, 0U);
    assert(send(g_program, NULL, SIGNAL_USR1) == 0);
    return_to_program();
    assert(in_handler(SIGNAL_USR1) && *mask_of(g_main) == bit(SIGNAL_TERM));
    assert(ends_in(send_usr1_to_self) == -SIGNAL_USR1);
}

static void test_own_stack(void) {
    reset();
    linux_stack_t stack = {.base = (uintptr_t)g_own_stack, .size = sizeof(g_own_stack)};
    linux_stack_t old;
    assert(call(linux_sys_sigaltstack, (uintptr_t)&stack, (uintptr_t)&old, 0U, 0U) == 0);
    assert(old.flags == 2 && old.size == 0U);
    set_action(SIGNAL_USR1, HANDLER, LINUX_SA_ONSTACK | LINUX_SA_NODEFER, 0U);
    assert(send(g_program, NULL, SIGNAL_USR1) == 0);
    return_to_program();
    const uintptr_t top = (uintptr_t)g_own_stack + sizeof(g_own_stack);
    assert(g_frame.sp > (uintptr_t)g_own_stack && g_frame.sp < top);
    /* A second one goes on where the first one is */
    const uintptr_t first = g_frame.sp;
    assert(send(g_program, NULL, SIGNAL_USR1) == 0);
    return_to_program();
    assert(g_frame.sp > (uintptr_t)g_own_stack && g_frame.sp < first);
    assert(call(linux_sys_sigaltstack, (uintptr_t)&stack, 0U, 0U, 0U) == -LINUX_EPERM);
    /* It never writes below its stack */
    g_frame.sp = (uintptr_t)g_own_stack + 256U;
    assert(send(g_program, NULL, SIGNAL_USR1) == 0);
    assert(ends_in(return_to_program) == -LINUX_SIGSEGV);

    reset();
    stack.size = 100U;
    assert(call(linux_sys_sigaltstack, (uintptr_t)&stack, 0U, 0U, 0U) == -LINUX_ENOMEM);
    stack.size = UINTPTR_MAX;
    assert(call(linux_sys_sigaltstack, (uintptr_t)&stack, 0U, 0U, 0U) == -LINUX_ENOMEM);
    stack.flags = 16;
    assert(call(linux_sys_sigaltstack, (uintptr_t)&stack, 0U, 0U, 0U) == -LINUX_EINVAL);
}

static void test_stack_without_room(void) {
    /* The program ends, or handles that on another stack */
    reset();
    set_action(SIGNAL_USR1, HANDLER, 0U, 0U);
    g_frame.sp = 1024U;
    assert(send(g_program, NULL, SIGNAL_USR1) == 0);
    assert(ends_in(return_to_program) == -LINUX_SIGSEGV);
    reset();
    const linux_stack_t stack = {.base = (uintptr_t)g_own_stack, .size = sizeof(g_own_stack)};
    assert(call(linux_sys_sigaltstack, (uintptr_t)&stack, 0U, 0U, 0U) == 0);
    set_action(SIGNAL_USR1, HANDLER, 0U, 0U);
    set_action(LINUX_SIGSEGV, HANDLER, LINUX_SA_ONSTACK, 0U);
    g_frame.sp = 1024U;
    assert(send(g_program, NULL, SIGNAL_USR1) == 0);
    return_to_program();
    if (g_frame.pc == PLACE) return_to_program(); /* the kernel looks again if there is a notice */
    assert(in_handler(LINUX_SIGSEGV));
}

static void leave_forged(void) { leave_handler(); }

static void test_forged_frames(void) {
    /* The CPU could not continue there */
    reset();
    set_action(SIGNAL_USR1, HANDLER, 0U, 0U);
    assert(send(g_program, NULL, SIGNAL_USR1) == 0);
    return_to_program();
    g_refuse_registers = true;
    const trap_frame_t inside = g_frame;
    assert(ends_in(leave_forged) == -LINUX_SIGSEGV);
    assert(g_frame.pc == inside.pc); /* nothing of it was taken over */

    /* No memory, and garbage where the vector registers should be */
    reset();
    g_frame.sp = 64U;
    assert(ends_in(leave_forged) == -LINUX_SIGSEGV);
    reset();
    memset(g_stack, 0xFF, sizeof(g_stack));
    g_frame.sp = (uintptr_t)g_stack + 1024U;
    assert(ends_in(leave_forged) == -LINUX_SIGSEGV);

    /* A frame can never block these */
    reset();
    set_action(SIGNAL_USR1, HANDLER, 0U, UINT64_MAX);
    assert(send(g_program, NULL, SIGNAL_USR1) == 0);
    return_to_program();
    assert((*mask_of(g_main) & (bit(LINUX_SIGKILL) | bit(SIGNAL_STOP))) == 0U);
}

static void interrupted_call(linux_repeat_t repeat, uint64_t end) {
    bh_syscall_ctx_t ctx = {.thread = g_main, .process = g_program, .frame = &g_frame};
    g_frame.gpr[0] = 77U; /* its number, or its first argument */
    const long result = end != 0U ? linux_interrupted_until(&ctx, end)
                                  : linux_interrupted(&ctx, repeat);
    assert(result == -LINUX_EINTR);
    g_frame.gpr[0] = (uintptr_t)result;
}

static void test_calls_go_on(void) {
    static const struct {
        linux_repeat_t repeat;
        uintptr_t flags;
        bool handled, again;
    } cases[] = {
        {LINUX_REPEAT_BY_ACTION, LINUX_SA_RESTART, true, true},
        {LINUX_REPEAT_BY_ACTION, 0U, true, false},
        {LINUX_REPEAT_ALWAYS, 0U, true, true},
        {LINUX_REPEAT_ALWAYS, 0U, false, true},
        {LINUX_REPEAT_UNHANDLED, LINUX_SA_RESTART, true, false},
        {LINUX_REPEAT_NOT, LINUX_SA_RESTART, true, false},
        {LINUX_REPEAT_BY_ACTION, 0U, false, true},
        {LINUX_REPEAT_UNHANDLED, 0U, false, true},
        {LINUX_REPEAT_NOT, 0U, false, false},
    };
    for (uint32_t i = 0U; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        reset();
        set_action(SIGNAL_USR1, HANDLER, cases[i].flags, 0U);
        if (cases[i].handled) assert(send(g_program, NULL, SIGNAL_USR1) == 0);
        interrupted_call(cases[i].repeat, 0U);
        return_to_program();
        assert(cases[i].handled == (g_frame.pc == HANDLER));
        if (cases[i].handled) leave_handler();
        assert(g_frame.pc == (cases[i].again ? PLACE - 2U : PLACE));
        assert(g_frame.gpr[0] == (cases[i].again ? 77U : (uintptr_t)-LINUX_EINTR));
    }

    /* A wait with an end keeps it once */
    reset();
    const bh_syscall_ctx_t ctx = {.thread = g_main, .process = g_program, .frame = &g_frame};
    interrupted_call(LINUX_REPEAT_UNHANDLED, 5000U);
    return_to_program();
    assert(g_frame.pc == PLACE - 2U);
    assert(linux_call_end(&ctx, 9000U) == 5000U && linux_call_end(&ctx, 9000U) == 9000U);
    /* Not after a handler, which may make calls that wait too */
    set_action(SIGNAL_USR1, HANDLER, 0U, 0U);
    assert(send(g_program, NULL, SIGNAL_USR1) == 0);
    interrupted_call(LINUX_REPEAT_UNHANDLED, 5000U);
    return_to_program();
    assert(g_frame.pc == HANDLER && linux_call_end(&ctx, 9000U) == 9000U);
}

static void test_mask_for_a_call(void) {
    reset();
    bh_syscall_ctx_t ctx = {.thread = g_main, .process = g_program, .frame = &g_frame};
    const uint64_t during = bit(SIGNAL_USR2);
    set_action(SIGNAL_USR1, HANDLER, 0U, 0U);
    *mask_of(g_main) = *mask_of(g_other) = bit(SIGNAL_USR1);
    assert(linux_mask_for_call(&ctx, (uintptr_t)&during, 4U) == -LINUX_EINVAL);
    assert(linux_mask_for_call(&ctx, BAD_ADDRESS, MASK_SIZE) == -LINUX_EFAULT);
    assert(linux_mask_for_call(&ctx, (uintptr_t)&during, MASK_SIZE) == 0);
    assert(*mask_of(g_main) == during && linux_mask_after_call(&ctx, 3) == 3);
    assert(*mask_of(g_main) == bit(SIGNAL_USR1));

    /* The handler runs with the mask of the call, and after it the first one is back */
    assert(linux_mask_for_call(&ctx, (uintptr_t)&during, MASK_SIZE) == 0);
    assert(send(g_program, NULL, SIGNAL_USR1) == 0 && g_notified == g_main);
    assert(linux_mask_after_call(&ctx, -LINUX_EINTR) == -LINUX_EINTR);
    return_to_program();
    assert(in_handler(SIGNAL_USR1) && *mask_of(g_main) == (during | bit(SIGNAL_USR1)));
    leave_handler();
    assert(*mask_of(g_main) == bit(SIGNAL_USR1));

    /* Another thread took the signal */
    assert(linux_mask_for_call(&ctx, (uintptr_t)&during, MASK_SIZE) == 0);
    assert(linux_mask_after_call(&ctx, -LINUX_EINTR) == -LINUX_EINTR);
    return_to_program();
    assert(*mask_of(g_main) == bit(SIGNAL_USR1));
}

static void test_faults(void) {
    static const struct {
        trap_class_t class;
        bool mapped;
        int signal, code;
        uintptr_t address;
    } cases[] = {
        {TRAP_CLASS_PAGE_FAULT, false, LINUX_SIGSEGV, 1, 0x5000U},
        {TRAP_CLASS_PAGE_FAULT, true, LINUX_SIGSEGV, 2, 0x5000U},
        {TRAP_CLASS_ILLEGAL_INSTR, true, LINUX_SIGILL, 1, PLACE},
        {TRAP_CLASS_ARITHMETIC, true, LINUX_SIGFPE, 1, PLACE},
        {TRAP_CLASS_BREAKPOINT, true, LINUX_SIGTRAP, 1, PLACE},
        {TRAP_CLASS_ALIGNMENT, true, LINUX_SIGBUS, 1, 0x5000U},
    };
    for (uint32_t i = 0U; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const trap_info_t trap = {.trap_class = cases[i].class, .fault_addr = 0x5000U, .ip = PLACE};
        reset();
        g_region_found = cases[i].mapped;
        assert(linux_handle_user_fault(g_main, &g_frame, &trap) != 0);
        assert(g_states[0].signals.fault == cases[i].signal);
        reset();
        g_region_found = cases[i].mapped;
        set_action(cases[i].signal, HANDLER, LINUX_SA_SIGINFO, 0U);
        assert(linux_handle_user_fault(g_main, &g_frame, &trap) == 0 && g_main->notice);
        return_to_program();
        assert(in_handler(cases[i].signal));
        const uint8_t *info = (const uint8_t *)g_frame.gpr[FIRST_ARGUMENT + 1U];
        int32_t code;
        uintptr_t address;
        memcpy(&code, info + 8U, sizeof(code));
        memcpy(&address, info + 16U, sizeof(address));
        assert(code == cases[i].code && address == cases[i].address);
        /* The same fault in the handler, which blocks the signal, ends the program */
        assert(linux_handle_user_fault(g_main, &g_frame, &trap) != 0);
        assert(g_states[0].signals.fault == cases[i].signal);
    }
    /* Its handler comes before the ones of others that wait */
    reset();
    const trap_info_t trap = {.trap_class = TRAP_CLASS_PAGE_FAULT, .fault_addr = 0x5000U};
    set_action(LINUX_SIGSEGV, HANDLER, 0U, 0U);
    set_action(1, HANDLER, 0U, 0U);
    assert(send(g_program, g_main, 1) == 0 && linux_handle_user_fault(g_main, &g_frame, &trap) == 0);
    return_to_program();
    assert(in_handler(LINUX_SIGSEGV));
}

static void test_calls_that_send(void) {
    reset();
    /* Only programs of the same family, by their numbers */
    assert(call(linux_sys_kill, 200U, 0U, 0U, 0U) == 0 && !g_ended);
    assert(call(linux_sys_kill, 300U, SIGNAL_TERM, 0U, 0U) == -LINUX_ESRCH && !g_ended);
    assert(call(linux_sys_kill, 200U, 65U, 0U, 0U) == -LINUX_EINVAL);
    assert(call(linux_sys_kill, (uintptr_t)-5, SIGNAL_TERM, 0U, 0U) == -LINUX_ESRCH && !g_ended);
    assert(call(linux_sys_kill, 200U, SIGNAL_TERM, 0U, 0U) == 0 && g_ended == &g_programs[1]);
    g_ended = NULL;
    assert(call(linux_sys_kill, (uintptr_t)-1, SIGNAL_TERM, 0U, 0U) == 0);
    assert(g_ended == &g_programs[1]); /* and not the caller */
    /* Groups */
    reset();
    g_states[0].group = 100;
    g_states[1].group = 200;
    g_states[2].group = 300;
    assert(call(linux_sys_kill, 0U, 0U, 0U, 0U) == 0);
    assert(call(linux_sys_kill, (uintptr_t)-300, SIGNAL_TERM, 0U, 0U) == -LINUX_ESRCH && !g_ended);
    assert(call(linux_sys_kill, (uintptr_t)INT32_MIN, SIGNAL_TERM, 0U, 0U) == -LINUX_ESRCH);
    assert(call(linux_sys_kill, (uintptr_t)-200, SIGNAL_TERM, 0U, 0U) == 0 &&
           g_ended == &g_programs[1]);
    g_ended = NULL;
    set_action(SIGNAL_TERM, HANDLER, 0U, 0U);
    assert(call(linux_sys_kill, 0U, SIGNAL_TERM, 0U, 0U) == 0 && !g_ended && g_notified == g_main);

    reset();
    set_action(SIGNAL_USR1, HANDLER, 0U, 0U);
    assert(call(linux_sys_tgkill, 100U, 101U, SIGNAL_USR1, 0U) == 0 && g_notified == g_other);
    assert(call(linux_sys_tgkill, 200U, 101U, SIGNAL_USR1, 0U) == -LINUX_ESRCH);
    assert(call(linux_sys_tgkill, 0U, 101U, SIGNAL_USR1, 0U) == -LINUX_EINVAL);
    assert(call(linux_sys_tkill, 0U, SIGNAL_USR1, 0U, 0U) == -LINUX_EINVAL);
    assert(call(linux_sys_tkill, 301U, SIGNAL_USR1, 0U, 0U) == -LINUX_ESRCH);
    assert(call(linux_sys_tkill, 101U, 0U, 0U, 0U) == 0);

    /* Nobody can look like the kernel */
    uint8_t info[LINUX_SIGINFO_BYTES] = {0};
    int32_t code = LINUX_SI_KERNEL;
    memcpy(info + 8U, &code, sizeof(code));
    assert(call(linux_sys_rt_sigqueueinfo, 200U, SIGNAL_TERM, (uintptr_t)info, 0U) == -LINUX_EPERM);
    code = LINUX_SI_QUEUE;
    memcpy(info + 8U, &code, sizeof(code));
    assert(call(linux_sys_rt_sigqueueinfo, 300U, SIGNAL_TERM, (uintptr_t)info, 0U) == -LINUX_ESRCH);
    assert(!g_ended);
    assert(call(linux_sys_rt_sigqueueinfo, 200U, SIGNAL_TERM, (uintptr_t)info, 0U) == 0 && g_ended);
}

static void test_actions(void) {
    reset();
    action_t action = {.handler = HANDLER, .flags = LINUX_SA_RESTORER, .restorer = RESTORER,
                       .mask = UINT64_MAX};
    action_t old;
    const uintptr_t given = (uintptr_t)&action;
    assert(call(linux_sys_rt_sigaction, LINUX_SIGKILL, given, 0U, MASK_SIZE) == -LINUX_EINVAL);
    assert(call(linux_sys_rt_sigaction, SIGNAL_STOP, given, 0U, MASK_SIZE) == -LINUX_EINVAL);
    assert(call(linux_sys_rt_sigaction, 0U, given, 0U, MASK_SIZE) == -LINUX_EINVAL);
    assert(call(linux_sys_rt_sigaction, 65U, given, 0U, MASK_SIZE) == -LINUX_EINVAL);
    assert(call(linux_sys_rt_sigaction, SIGNAL_USR1, given, 0U, 4U) == -LINUX_EINVAL);
    assert(call(linux_sys_rt_sigaction, SIGNAL_USR1, BAD_ADDRESS, 0U, MASK_SIZE) == -LINUX_EFAULT);
    assert(call(linux_sys_rt_sigaction, SIGNAL_USR1, given, 0U, MASK_SIZE) == 0);
    assert(call(linux_sys_rt_sigaction, SIGNAL_USR1, 0U, (uintptr_t)&old, MASK_SIZE) == 0);
    assert(old.handler == HANDLER && old.flags == LINUX_SA_RESTORER && old.restorer == RESTORER &&
           old.mask == ~(bit(LINUX_SIGKILL) | bit(SIGNAL_STOP)));
#if defined(__aarch64__)
    /* The code after a handler, which nobody can write */
    action.flags = 0U;
    assert(call(linux_sys_rt_sigaction, SIGNAL_USR1, given, 0U, MASK_SIZE) == 0);
    assert(g_states[0].signals.trampoline == (uintptr_t)g_page &&
           g_page_protection == (VM_PROT_READ | VM_PROT_EXEC | VM_PROT_USER));
#endif
}

static void test_other_programs(void) {
    /* fork() */
    reset();
    set_action(SIGNAL_USR1, HANDLER, 0U, 0U);
    g_states[0].signals.pending = bit(SIGNAL_TERM);
    linux_signals_copy(&g_states[1].signals, &g_states[0].signals);
    assert(g_states[1].signals.actions[SIGNAL_USR1 - 1].handler == HANDLER &&
           g_states[1].signals.pending == 0U);
    /* execve() */
    set_action(SIGNAL_USR2, LINUX_SIG_IGN, LINUX_SA_RESTART, 1U);
    linux_signals_for_exec(&g_states[0].signals);
    const linux_action_t *actions = g_states[0].signals.actions;
    assert(actions[SIGNAL_USR1 - 1].handler == LINUX_SIG_DFL &&
           actions[SIGNAL_USR2 - 1].handler == LINUX_SIG_IGN &&
           actions[SIGNAL_USR2 - 1].flags == 0U);
    /* Another thread goes on, with what waits for the calling one */
    reset();
    *mask_of(g_main) = bit(SIGNAL_USR1);
    assert(send(g_program, g_main, SIGNAL_USR1) == 0);
    bh_thread_t next = {.process = g_program, .thread_id = 150U};
    linux_signals_replace_thread(&next);
    assert(*mask_of(&next) == bit(SIGNAL_USR1) && !next.notice &&
           next.personality_data[LINUX_THREAD_PENDING] == bit(SIGNAL_USR1) &&
           g_states[0].signals.queue[0].thread_id == 150U);

    /* The end of a child */
    reset();
    const linux_signal_info_t info = {.number = LINUX_SIGCHLD, .code = LINUX_CLD_EXITED,
                                      .sender = 200, .status = 3};
    assert(linux_signal_child_ended(g_program, &info) && !g_notified);
    set_action(LINUX_SIGCHLD, HANDLER, LINUX_SA_NOCLDWAIT, 0U);
    assert(!linux_signal_child_ended(g_program, &info) && g_notified == g_main);
    set_action(LINUX_SIGCHLD, LINUX_SIG_IGN, 0U, 0U);
    assert(!linux_signal_child_ended(g_program, &info));
    /* It stopped */
    set_action(LINUX_SIGCHLD, HANDLER, LINUX_SA_NOCLDSTOP, 0U);
    g_notified = NULL;
    linux_signal_child_changed(g_program, &info);
    assert(!g_notified);
    set_action(LINUX_SIGCHLD, HANDLER, 0U, 0U);
    linux_signal_child_changed(g_program, &info);
    assert(g_notified == g_main);
}

/* Another thread took the signal, so the wait goes on */
static void test_signal_is_gone(void) {
    reset();
    g_main->notice = true;
    assert(!linux_signal_waits() && !g_main->notice);
    assert(!linux_sleep_or_signal(700U) && g_now == 700U);
}

int main(void) {
    test_who_takes_it();
    test_without_handler();
    test_stop();
    test_stop_and_go_on();
    test_ignored();
    test_queue();
    test_queue_after_threads();
    test_passed_on();
    test_await();
    test_handler();
    test_own_stack();
    test_stack_without_room();
    test_forged_frames();
    test_calls_go_on();
    test_mask_for_a_call();
    test_faults();
    test_calls_that_send();
    test_actions();
    test_other_programs();
    test_signal_is_gone();
    printf("test_linux_signals passed\n");
    return 0;
}
