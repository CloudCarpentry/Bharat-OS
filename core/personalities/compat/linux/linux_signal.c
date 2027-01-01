/* SPDX-License-Identifier: MIT */
#include "linux_signal.h"

#include "lib/base/string.h"
#include "linux_compat.h"
#include "linux_errno.h"
#include "linux_family.h"
#include "linux_group.h"
#include "linux_signal_frame.h"
#include "linux_thread.h"
#include "mm/aspace.h"
#include "mm/vm_mapping.h"
#include "process/user_thread.h"
#include "syscall/usercopy.h"
#include "time/ktime.h"
#include "trap_api.h"

_Static_assert(LINUX_THREAD_WORDS <= THREAD_PERSONALITY_WORDS, "a thread has room for them");

/* A program can neither handle, ignore nor block these */
#define ALWAYS ((1ULL << (LINUX_SIGKILL - 1)) | (1ULL << (LINUX_SIGSTOP - 1)))
#define STOPS ((1ULL << (LINUX_SIGSTOP - 1)) | (1ULL << (LINUX_SIGTSTP - 1)) | \
               (1ULL << (LINUX_SIGTTIN - 1)) | (1ULL << (LINUX_SIGTTOU - 1)))
#define MASK_BYTES sizeof(uint64_t)

static uint64_t *word_of(bh_thread_t *thread, uint32_t word) {
    return &thread->personality_data[word];
}

/* Others read these while the thread changes them. Not every 32-bit CPU can do that with 64 bits
 * at once. It does not have to: each signal has its bit in one of the halves. */
static uint64_t read_word(const bh_thread_t *thread, uint32_t word) {
#if __SIZEOF_POINTER__ == 8
    return __atomic_load_n(&thread->personality_data[word], __ATOMIC_SEQ_CST);
#else
    const uint32_t *half = (const uint32_t *)(const void *)&thread->personality_data[word];
    const uint32_t low = __atomic_load_n(&half[0], __ATOMIC_SEQ_CST);
    return low | (uint64_t)__atomic_load_n(&half[1], __ATOMIC_SEQ_CST) << 32;
#endif
}

static void write_word(bh_thread_t *thread, uint32_t word, uint64_t value) {
#if __SIZEOF_POINTER__ == 8
    __atomic_store_n(&thread->personality_data[word], value, __ATOMIC_SEQ_CST);
#else
    uint32_t *half = (uint32_t *)(void *)&thread->personality_data[word];
    __atomic_store_n(&half[0], (uint32_t)value, __ATOMIC_SEQ_CST);
    __atomic_store_n(&half[1], (uint32_t)(value >> 32), __ATOMIC_SEQ_CST);
#endif
}

static linux_signals_t *signals_of(const bh_process_t *process) {
    linux_process_state_t *state = __atomic_load_n(&process->personality_data, __ATOMIC_SEQ_CST);
    return state ? &state->signals : NULL;
}

static bool is_ignored_by_default(int number) {
    return number == LINUX_SIGCHLD || number == LINUX_SIGCONT || number == LINUX_SIGURG ||
           number == LINUX_SIGWINCH;
}

static bool stops_by_default(int number) {
    return (linux_signal_bit(number) & STOPS) != 0U;
}

static bool is_ignored(const linux_action_t *action, int number) {
    return action->handler == LINUX_SIG_IGN ||
           (action->handler == LINUX_SIG_DFL && is_ignored_by_default(number));
}

static bool ends_program(const linux_action_t *action, int number) {
    return action->handler == LINUX_SIG_DFL && !is_ignored_by_default(number) &&
           !stops_by_default(number);
}

static bool stops_program(const linux_action_t *action, int number) {
    return action->handler == LINUX_SIG_DFL && stops_by_default(number);
}

/* Signals that the thread takes now */
static uint64_t wanted_by(const bh_thread_t *thread) {
    return ~read_word(thread, LINUX_THREAD_SIGNAL_MASK) | read_word(thread, LINUX_THREAD_AWAITED);
}

/* With the lock held, from here to take() */
static linux_signal_info_t *find_info(linux_signals_t *signals, uint64_t thread_id, int number) {
    linux_signal_info_t *first = NULL;
    for (uint32_t i = 0U; i < LINUX_SIGNAL_QUEUE; ++i) {
        linux_signal_info_t *info = &signals->queue[i];
        if (info->number != number || info->thread_id != thread_id) continue;
        if (!first || (int32_t)(info->order - first->order) < 0) first = info;
    }
    return first;
}

static linux_signal_info_t *free_info(linux_signals_t *signals) {
    for (uint32_t i = 0U; i < LINUX_SIGNAL_QUEUE; ++i)
        if (signals->queue[i].number == 0) return &signals->queue[i];
    return NULL;
}

static long add(linux_signals_t *signals, bh_thread_t *thread, const linux_signal_info_t *info) {
    uint64_t *pending = thread ? word_of(thread, LINUX_THREAD_PENDING) : &signals->pending;
    const uint64_t bit = linux_signal_bit(info->number);
    if (info->number < LINUX_SIGNAL_REALTIME && (*pending & bit) != 0U) return 0;
    linux_signal_info_t *place = free_info(signals);
    if (place) {
        *place = *info;
        place->thread_id = thread ? thread->thread_id : 0U;
        place->order = signals->order++;
    } else if (info->number >= LINUX_SIGNAL_REALTIME) {
        return -LINUX_EAGAIN;
    } /* otherwise it arrives without what there is to say about it */
    *pending |= bit;
    return 0;
}

/* What waits for other threads. What waits for the program stays. */
static void forget_threads_except(linux_signals_t *signals, uint64_t thread_id) {
    for (uint32_t i = 0U; i < LINUX_SIGNAL_QUEUE; ++i) {
        linux_signal_info_t *info = &signals->queue[i];
        if (info->thread_id != 0U && info->thread_id != thread_id) info->number = 0;
    }
}

static void forget(linux_signals_t *signals, uint64_t thread_id, int number) {
    linux_signal_info_t *info;
    while ((info = find_info(signals, thread_id, number)) != NULL) info->number = 0;
}

/* Those that wait for the program and for its threads */
static void forget_all(const bh_process_t *process, linux_signals_t *signals, uint64_t bits) {
    uint32_t cursor = 0U;
    bh_thread_t *thread;
    signals->pending &= ~bits;
    while ((thread = process_next_thread(process->process_id, &cursor)) != NULL)
        *word_of(thread, LINUX_THREAD_PENDING) &= ~bits;
    for (uint32_t i = 0U; i < LINUX_SIGNAL_QUEUE; ++i) {
        linux_signal_info_t *info = &signals->queue[i];
        if (info->number != 0 && (linux_signal_bit(info->number) & bits) != 0U) info->number = 0;
    }
}

static bool take_from(linux_signals_t *signals, uint64_t *pending, uint64_t thread_id,
                      uint64_t wanted, linux_signal_info_t *out) {
    /* What a fault caused comes first, because the program stands where the fault is */
    static const uint64_t faults =
        1ULL << (LINUX_SIGSEGV - 1) | 1ULL << (LINUX_SIGBUS - 1) | 1ULL << (LINUX_SIGILL - 1) |
        1ULL << (LINUX_SIGTRAP - 1) | 1ULL << (LINUX_SIGFPE - 1) | 1ULL << (LINUX_SIGSYS - 1);
    uint64_t ready = *pending & wanted;
    if (ready == 0U) return false;
    if ((ready & linux_signal_bit(LINUX_SIGKILL)) != 0U) ready = linux_signal_bit(LINUX_SIGKILL);
    else if ((ready & faults) != 0U) ready &= faults;
    const int number = __builtin_ctzll(ready) + 1;
    linux_signal_info_t *info = find_info(signals, thread_id, number);
    if (info) {
        *out = *info;
        info->number = 0;
    } else {
        *out = (linux_signal_info_t){.number = number, .code = LINUX_SI_USER};
    }
    if (!find_info(signals, thread_id, number)) *pending &= ~linux_signal_bit(number);
    return true;
}

static bool take(linux_signals_t *signals, bh_thread_t *thread, uint64_t wanted,
                 linux_signal_info_t *out) {
    return take_from(signals, word_of(thread, LINUX_THREAD_PENDING), thread->thread_id, wanted,
                     out) ||
           take_from(signals, &signals->pending, 0U, wanted, out);
}

/* A thread that takes the signal, the first one of the program if it does. On the home CPU of
 * the program, as all that looks for its threads. */
static bh_thread_t *find_taker(const bh_process_t *process, uint64_t bit, uint64_t except) {
    uint32_t cursor = 0U;
    bh_thread_t *thread;
    bh_thread_t *taker = NULL;
    while ((thread = process_next_thread(process->process_id, &cursor)) != NULL) {
        if (thread->thread_id == except || read_word(thread, LINUX_THREAD_STATE) == LINUX_THREAD_LEAVES ||
            (wanted_by(thread) & bit) == 0U) continue;
        if (!taker || thread->thread_id == process->first_thread_id) taker = thread;
    }
    return taker;
}

/* Signals for the program that this thread was told of, but does not take any more. Each may
 * have another taker. */
static void pass_on(const bh_process_t *process, linux_signals_t *signals, uint64_t numbers,
                    uint64_t thread_id) {
    for (; numbers != 0U; numbers &= numbers - 1U) {
        const uint64_t bit = numbers & (~numbers + 1U);
        spin_lock(&signals->lock);
        bh_thread_t *taker =
            (signals->pending & bit) != 0U ? find_taker(process, bit, thread_id) : NULL;
        spin_unlock(&signals->lock);
        if (taker) thread_notify(taker);
    }
}

/* Of the calling thread, that took these until now */
static void pass_on_blocked(const bh_thread_t *thread, linux_signals_t *signals,
                            uint64_t numbers) {
    /* If the home CPU does not answer, none of the others runs a system call either */
    if (numbers != 0U && sched_begin_kernel_work() == K_OK)
        pass_on(thread->process, signals, numbers, thread->thread_id);
}

/* Of the calling thread */
static void set_mask(bh_thread_t *thread, uint64_t mask) {
    const uint64_t blocked = mask & ~read_word(thread, LINUX_THREAD_SIGNAL_MASK);
    write_word(thread, LINUX_THREAD_SIGNAL_MASK, mask & ~ALWAYS);
    /* Who sends the first signal of a program makes this first, and then reads the mask */
    linux_signals_t *signals = signals_of(thread->process);
    if (!signals) return;
    spin_lock(&signals->lock);
    if (((signals->pending | *word_of(thread, LINUX_THREAD_PENDING)) & ~mask) != 0U)
        __atomic_store_n(&thread->notice, true, __ATOMIC_SEQ_CST);
    const uint64_t left = signals->pending & blocked;
    spin_unlock(&signals->lock);
    pass_on_blocked(thread, signals, left);
}

long linux_signal_send(bh_process_t *process, bh_thread_t *thread,
                       const linux_signal_info_t *info) {
    linux_process_state_t *state = linux_get_or_create_process_state(process);
    if (!state) return -LINUX_ENOMEM;
    linux_signals_t *signals = &state->signals;
    const uint64_t bit = linux_signal_bit(info->number);
    /* It does not come back to its program. As on Linux, that is no failure. */
    if (thread && read_word(thread, LINUX_THREAD_STATE) == LINUX_THREAD_LEAVES) return 0;
    spin_lock(&signals->lock);
    /* Whatever the program does with them: to stop and to go on cancel each other */
    if (info->number == LINUX_SIGCONT) forget_all(process, signals, STOPS);
    else if (stops_by_default(info->number))
        forget_all(process, signals, linux_signal_bit(LINUX_SIGCONT));
    const linux_action_t *action = &signals->actions[info->number - 1];
    bh_thread_t *taker = !thread ? find_taker(process, bit, 0U)
                         : (wanted_by(thread) & bit) != 0U ? thread : NULL;
    const bool awaited = taker && (read_word(taker, LINUX_THREAD_AWAITED) & bit) != 0U;
    long result = 0;
    bool ends = false;
    if (taker && !awaited && is_ignored(action, info->number)) {
        taker = NULL;
    } else {
        /* A blocked one waits even if it is ignored: that may change */
        ends = taker && !awaited && ends_program(action, info->number);
        result = add(signals, thread, info);
    }
    spin_unlock(&signals->lock);
    if (info->number == LINUX_SIGCONT) linux_stop_end(process, &signals->stop);
    if (result != 0 || !taker) return result;
    /* Its threads look when it goes on. Only this one does not wait for that. */
    if (signals->stop.number != 0 && info->number != LINUX_SIGKILL) return 0;

    if (ends) {
        /* Whatever its threads do now, also in the kernel */
        if (process == sched_current_process())
            user_process_exit(process, linux_status_of_signal(info->number));
        process_record_end(process, PROCESS_EXITED, linux_status_of_signal(info->number));
        (void)process_end_threads(process); /* repeated later if a CPU does not answer */
    } else {
        thread_notify(taker);
    }
    return 0;
}

bool linux_signal_waits(void) {
    bh_thread_t *thread = sched_current_thread();
    linux_signals_t *signals = signals_of(thread->process);
    if (!signals) return false;
    spin_lock(&signals->lock);
    const bool waits = ((signals->pending | *word_of(thread, LINUX_THREAD_PENDING)) &
                        ~read_word(thread, LINUX_THREAD_SIGNAL_MASK)) != 0U ||
                       linux_stop_is_due(&signals->stop);
    /* Another thread took it. Without this, no wait would last. */
    if (!waits) __atomic_store_n(&thread->notice, false, __ATOMIC_SEQ_CST);
    spin_unlock(&signals->lock);
    return waits;
}

bool linux_sleep_or_signal(uint64_t until_ns) {
    while (until_ns == WAIT_NO_END || bh_ktime_now() < until_ns) {
        wait_set_t set;
        wait_set_begin(&set, NULL, 0U);
        if (wait_set_finish(&set, until_ns) == K_ERR_INTERRUPTED && linux_signal_waits())
            return true;
    }
    return false;
}

long linux_interrupted(bh_syscall_ctx_t *ctx, linux_repeat_t repeat) {
    if (ctx->frame && repeat != LINUX_REPEAT_NOT) {
        *word_of(ctx->thread, LINUX_THREAD_REPEAT) = repeat;
        *word_of(ctx->thread, LINUX_THREAD_REPEAT_REGISTER) =
            arch_trap_get_syscall_return(ctx->frame);
        *word_of(ctx->thread, LINUX_THREAD_REPEAT_END) = 0U;
    }
    return -LINUX_EINTR;
}

long linux_interrupted_until(bh_syscall_ctx_t *ctx, uint64_t end) {
    const long result = linux_interrupted(ctx, LINUX_REPEAT_UNHANDLED);
    *word_of(ctx->thread, LINUX_THREAD_REPEAT_END) = end;
    return result;
}

uint64_t linux_call_end(const bh_syscall_ctx_t *ctx, uint64_t end) {
    if (!ctx->thread || *word_of(ctx->thread, LINUX_THREAD_REPEAT) != LINUX_REPEAT_CONTINUED)
        return end;
    *word_of(ctx->thread, LINUX_THREAD_REPEAT) = LINUX_REPEAT_NOT;
    return *word_of(ctx->thread, LINUX_THREAD_REPEAT_END);
}

void linux_not_interrupted(const bh_syscall_ctx_t *ctx) {
    if (ctx->thread) *word_of(ctx->thread, LINUX_THREAD_REPEAT) = LINUX_REPEAT_NOT;
}

/* No handler runs, or one that lets the call go on */
static void repeat_call(bh_thread_t *thread, trap_frame_t *frame) {
    arch_trap_repeat_syscall(
        frame, (uintptr_t)*word_of(thread, LINUX_THREAD_REPEAT_REGISTER));
}

static void repeat_unhandled(bh_thread_t *thread, trap_frame_t *frame) {
    uint64_t *repeat = word_of(thread, LINUX_THREAD_REPEAT);
    if (*repeat == LINUX_REPEAT_NOT || *repeat == LINUX_REPEAT_CONTINUED) return;
    repeat_call(thread, frame);
    *repeat = *word_of(thread, LINUX_THREAD_REPEAT_END) != 0U ? LINUX_REPEAT_CONTINUED
                                                             : LINUX_REPEAT_NOT;
}

static void repeat_handled(bh_thread_t *thread, trap_frame_t *frame, const linux_action_t *action) {
    uint64_t *repeat = word_of(thread, LINUX_THREAD_REPEAT);
    if (*repeat == LINUX_REPEAT_ALWAYS ||
        (*repeat == LINUX_REPEAT_BY_ACTION && (action->flags & LINUX_SA_RESTART) != 0U))
        repeat_call(thread, frame);
    *repeat = LINUX_REPEAT_NOT;
}

static __attribute__((noreturn)) void end_program(bh_thread_t *thread, int number) {
    /* As trap_dispatch() if the home CPU does not answer */
    if (sched_begin_kernel_work() != K_OK) (void)thread_raise_fault(thread, THREAD_FAULT_SEGV);
    user_process_exit(thread->process, linux_status_of_signal(number));
}

/* A fault, at the place where the program stands. False if no handler takes it, and then the
 * program ends, as on Linux also if it blocks or ignores the signal. */
static bool raise_fault(bh_thread_t *thread, int number, int code, uintptr_t address) {
    linux_process_state_t *state = linux_get_or_create_process_state(thread->process);
    if (!state) return false;
    linux_signals_t *signals = &state->signals;
    const linux_signal_info_t info = {.number = number, .code = code, .value = address};
    spin_lock(&signals->lock);
    const bool handled = signals->actions[number - 1].handler > LINUX_SIG_IGN &&
                         (read_word(thread, LINUX_THREAD_SIGNAL_MASK) & linux_signal_bit(number)) == 0U;
    if (handled) {
        *word_of(thread, LINUX_THREAD_PENDING) &= ~linux_signal_bit(number);
        forget(signals, thread->thread_id, number);
        (void)add(signals, thread, &info);
        __atomic_store_n(&thread->notice, true, __ATOMIC_SEQ_CST);
    } else if (signals->fault == 0) {
        signals->fault = number;
    }
    spin_unlock(&signals->lock);
    return handled;
}

/* False if the program ends there, or if there is no more than the rest to do */
static bool handle(bh_thread_t *thread, trap_frame_t *frame, linux_signals_t *signals,
                   const linux_action_t *action, const linux_signal_info_t *info) {
    repeat_handled(thread, frame, action);
    /* What rt_sigsuspend() and the like replaced comes back after the handler */
    const uint64_t mask = read_word(thread, LINUX_THREAD_SIGNAL_MASK);
    const bool keeps = *word_of(thread, LINUX_THREAD_KEEPS_MASK) != 0U;
    const uint64_t kept = keeps ? *word_of(thread, LINUX_THREAD_KEPT_MASK) : mask;
    *word_of(thread, LINUX_THREAD_KEEPS_MASK) = 0U;
    if (!linux_frame_enter(thread, frame, action, info, kept, signals->trampoline)) {
        if (info->number == LINUX_SIGSEGV ||
            !raise_fault(thread, LINUX_SIGSEGV, LINUX_SI_KERNEL, 0U))
            end_program(thread, LINUX_SIGSEGV);
        set_mask(thread, kept);
        return false;
    }
    set_mask(thread, mask | action->mask |
                         ((action->flags & LINUX_SA_NODEFER) != 0U
                              ? 0U : linux_signal_bit(info->number)));
    return true;
}

void linux_before_user_return(bh_thread_t *thread, trap_frame_t *frame) {
    __atomic_store_n(&thread->notice, false, __ATOMIC_SEQ_CST);
    linux_signals_t *signals = signals_of(thread->process);
    if (!signals) return;
    linux_signal_info_t info;
    for (;;) {
        if (linux_stop_is_due(&signals->stop) && !linux_stop_here(thread, &signals->stop)) return;
        spin_lock(&signals->lock);
        if (!take(signals, thread, ~read_word(thread, LINUX_THREAD_SIGNAL_MASK), &info)) {
            spin_unlock(&signals->lock);
            break;
        }
        linux_action_t *kept = &signals->actions[info.number - 1];
        const linux_action_t action = *kept;
        if (action.handler > LINUX_SIG_IGN && (action.flags & LINUX_SA_RESETHAND) != 0U)
            kept->handler = LINUX_SIG_DFL;
        const bool stops = stops_program(&action, info.number);
        if (stops && signals->stop.wanted != LINUX_SIGSTOP)
            __atomic_store_n(&signals->stop.wanted, info.number, __ATOMIC_RELEASE);
        spin_unlock(&signals->lock);
        if (stops || is_ignored(&action, info.number)) continue;
        if (ends_program(&action, info.number)) end_program(thread, info.number);
        /* Another signal comes back here, and its handler then runs first */
        if (handle(thread, frame, signals, &action, &info)) return;
    }
    repeat_unhandled(thread, frame);
    if (*word_of(thread, LINUX_THREAD_KEEPS_MASK) != 0U) {
        *word_of(thread, LINUX_THREAD_KEEPS_MASK) = 0U;
        set_mask(thread, *word_of(thread, LINUX_THREAD_KEPT_MASK));
    }
}

int linux_handle_user_fault(bh_thread_t *thread, trap_frame_t *frame, const trap_info_t *info) {
    enum { FIRST_CODE = 1, NOT_ALLOWED = 2 }; /* what most faults have, and SEGV_ACCERR */
    int number = LINUX_SIGSEGV;
    int code = LINUX_SI_KERNEL;
    uintptr_t address = info->ip;
    (void)frame;
    switch (info->trap_class) {
    case TRAP_CLASS_ILLEGAL_INSTR: number = LINUX_SIGILL; code = FIRST_CODE; break;
    case TRAP_CLASS_ARITHMETIC: number = LINUX_SIGFPE; code = FIRST_CODE; break;
    case TRAP_CLASS_BREAKPOINT: number = LINUX_SIGTRAP; code = FIRST_CODE; break;
    case TRAP_CLASS_ALIGNMENT:
        number = LINUX_SIGBUS;
        code = FIRST_CODE;
        address = info->fault_addr;
        break;
    case TRAP_CLASS_PAGE_FAULT:
    case TRAP_CLASS_ACCESS_FAULT:
        address = info->fault_addr;
        code = aspace_lookup_region(thread->process->addr_space, address) ? NOT_ALLOWED
                                                                          : FIRST_CODE;
        break;
    default: address = 0U; break;
    }
    return raise_fault(thread, number, code, address) ? 0 : -1;
}

/* What the family needs */

void linux_signals_copy(linux_signals_t *to, const linux_signals_t *from) {
    memcpy(to->actions, from->actions, sizeof(to->actions));
    to->trampoline = from->trampoline;
}

void linux_signals_for_exec(linux_signals_t *signals) {
    spin_lock(&signals->lock);
    for (uint32_t i = 0U; i < LINUX_SIGNALS; ++i) {
        const bool ignored = signals->actions[i].handler == LINUX_SIG_IGN;
        signals->actions[i] =
            (linux_action_t){.handler = ignored ? LINUX_SIG_IGN : LINUX_SIG_DFL};
    }
    signals->trampoline = 0U;
    spin_unlock(&signals->lock);
}

void linux_signals_new_thread(bh_thread_t *thread) {
    const bh_thread_t *caller = sched_current_thread();
    write_word(thread, LINUX_THREAD_SIGNAL_MASK, read_word(caller, LINUX_THREAD_SIGNAL_MASK));
}

void linux_signals_replace_thread(bh_thread_t *thread) {
    bh_thread_t *caller = sched_current_thread();
    linux_signals_t *signals = signals_of(caller->process);
    linux_signals_new_thread(thread);
    spin_lock(&signals->lock);
    /* The kernel ended the other threads, without a call of linux_signals_thread_ends() */
    forget_threads_except(signals, caller->thread_id);
    *word_of(thread, LINUX_THREAD_PENDING) = *word_of(caller, LINUX_THREAD_PENDING);
    *word_of(caller, LINUX_THREAD_PENDING) = 0U;
    for (uint32_t i = 0U; i < LINUX_SIGNAL_QUEUE; ++i)
        if (signals->queue[i].thread_id == caller->thread_id)
            signals->queue[i].thread_id = thread->thread_id;
    /* It looks as soon as it is in its program */
    if (((signals->pending | *word_of(thread, LINUX_THREAD_PENDING)) &
         ~read_word(thread, LINUX_THREAD_SIGNAL_MASK)) != 0U ||
        linux_stop_is_due(&signals->stop)) thread->notice = true;
    spin_unlock(&signals->lock);
}

void linux_signals_thread_ends(bh_process_t *process, uint64_t thread_id) {
    linux_signals_t *signals = signals_of(process);
    if (!signals) return;
    spin_lock(&signals->lock);
    for (uint32_t i = 0U; i < LINUX_SIGNAL_QUEUE; ++i)
        if (signals->queue[i].thread_id == thread_id) signals->queue[i].number = 0;
    const uint64_t left = signals->pending;
    spin_unlock(&signals->lock);
    pass_on(process, signals, left, thread_id);
    linux_stop_without(process, &signals->stop);
}

bool linux_signal_child_ended(bh_process_t *parent, const linux_signal_info_t *info) {
    const linux_signals_t *signals = signals_of(parent);
    const linux_action_t *action = &signals->actions[LINUX_SIGCHLD - 1];
    const bool asks = action->handler != LINUX_SIG_IGN &&
                      (action->flags & LINUX_SA_NOCLDWAIT) == 0U;
    (void)linux_signal_send(parent, NULL, info); /* it is no real-time signal, so it arrives */
    return asks;
}

void linux_signal_child_changed(bh_process_t *parent, const linux_signal_info_t *info) {
    if ((signals_of(parent)->actions[LINUX_SIGCHLD - 1].flags & LINUX_SA_NOCLDSTOP) == 0U)
        (void)linux_signal_send(parent, NULL, info);
}

/* System calls */

static bh_operation_result_t result_of(long value) { return bh_op_result_value(value); }

static bool is_signal(uintptr_t number) { return number >= 1U && number <= LINUX_SIGNALS; }

/* struct sigaction of the kernel. RISC-V never had sa_restorer. */
typedef struct {
    uintptr_t handler;
    uintptr_t flags;
#if !defined(__riscv)
    uintptr_t restorer;
#endif
    uint32_t mask[2]; /* which begins at a multiple of 4 on 32-bit CPUs */
} user_action_t;

/* Programs that do not bring the code after a handler get it with their first handler */
static bool map_trampoline(bh_process_t *process, linux_signals_t *signals) {
    const void *code;
    const size_t size = linux_trampoline_code(&code);
    uintptr_t address = 0U;
    if (size == 0U || signals->trampoline != 0U) return true;
    vm_map_request_t request = {.length = PAGE_SIZE,
                                .prot = VM_PROT_READ | VM_PROT_WRITE | VM_PROT_USER,
                                .type = VM_MAP_TYPE_ANON};
    if (vm_find_free_range(process->addr_space, PAGE_SIZE, &request.hint) != K_OK ||
        vm_map_region(process->addr_space, &request, &address) != K_OK) return false;
    if (bh_copy_to_user((void *)address, code, size) != BH_OK ||
        vm_protect_region(process->addr_space, address, PAGE_SIZE,
                          VM_PROT_READ | VM_PROT_EXEC | VM_PROT_USER) != K_OK) {
        (void)vm_unmap_region(process->addr_space, address, PAGE_SIZE);
        return false;
    }
    signals->trampoline = address;
    return true;
}

static bool provide_trampoline(bh_process_t *process, linux_signals_t *signals) {
    const uint32_t begun = aspace_begin_change(process->addr_space);
    const bool done = map_trampoline(process, signals);
    aspace_end_change(process->addr_space, begun);
    return done;
}

bh_operation_result_t linux_sys_rt_sigaction(bh_syscall_ctx_t *ctx) {
    const uintptr_t number = ctx->regs.arg[0];
    user_action_t given;
    if (!is_signal(number) || ctx->regs.arg[3] != MASK_BYTES) return result_of(-LINUX_EINVAL);
    const uint64_t bit = linux_signal_bit((int)number);
    if (ctx->regs.arg[1] != 0U) {
        if ((bit & ALWAYS) != 0U) return result_of(-LINUX_EINVAL);
        if (bh_copy_from_user(&given, (const void *)ctx->regs.arg[1], sizeof(given)) != BH_OK)
            return result_of(-LINUX_EFAULT);
    }
    linux_process_state_t *state = linux_get_or_create_process_state(ctx->process);
    if (!state) return result_of(-LINUX_ENOMEM);
    linux_signals_t *signals = &state->signals;
    linux_action_t next = {0};
    if (ctx->regs.arg[1] != 0U) {
        next.handler = given.handler;
        next.flags = given.flags;
#if !defined(__riscv)
        next.restorer = given.restorer;
#endif
        next.mask = (given.mask[0] | (uint64_t)given.mask[1] << 32) & ~ALWAYS;
        if (next.handler > LINUX_SIG_IGN && (next.flags & LINUX_SA_RESTORER) == 0U &&
            !provide_trampoline(ctx->process, signals)) return result_of(-LINUX_ENOMEM);
    }

    linux_action_t *action = &signals->actions[number - 1U];
    spin_lock(&signals->lock);
    const linux_action_t old = *action;
    if (ctx->regs.arg[1] != 0U) {
        *action = next;
        if (is_ignored(&next, (int)number)) {
            /* POSIX: this also drops one that waits */
            forget_all(ctx->process, signals, bit);
        }
    }
    spin_unlock(&signals->lock);

    if (ctx->regs.arg[2] == 0U) return result_of(0);
    memset(&given, 0, sizeof(given));
    given.handler = old.handler;
    given.flags = old.flags;
#if !defined(__riscv)
    given.restorer = old.restorer;
#endif
    given.mask[0] = (uint32_t)old.mask;
    given.mask[1] = (uint32_t)(old.mask >> 32);
    return result_of(bh_copy_to_user((void *)ctx->regs.arg[2], &given, sizeof(given)) == BH_OK
                         ? 0 : -LINUX_EFAULT);
}

static long read_mask(uint64_t *mask, uintptr_t address, uintptr_t size) {
    if (size != MASK_BYTES) return -LINUX_EINVAL;
    return bh_copy_from_user(mask, (const void *)address, MASK_BYTES) == BH_OK ? 0 : -LINUX_EFAULT;
}

bh_operation_result_t linux_sys_rt_sigprocmask(bh_syscall_ctx_t *ctx) {
    enum { BLOCK = 0, UNBLOCK = 1, SET = 2 };
    if (!ctx || !ctx->thread) return result_of(-LINUX_EINVAL);
    const uint64_t old = read_word(ctx->thread, LINUX_THREAD_SIGNAL_MASK);
    if (ctx->regs.arg[3] != MASK_BYTES) return result_of(-LINUX_EINVAL);
    if (ctx->regs.arg[1] != 0U) {
        uint64_t mask = 0U;
        const long failed = read_mask(&mask, ctx->regs.arg[1], MASK_BYTES);
        if (failed != 0) return result_of(failed);
        switch ((int)ctx->regs.arg[0]) {
        case BLOCK: mask |= old; break;
        case UNBLOCK: mask = old & ~mask; break;
        case SET: break;
        default: return result_of(-LINUX_EINVAL);
        }
        set_mask(ctx->thread, mask);
    }
    if (ctx->regs.arg[2] != 0U &&
        bh_copy_to_user((void *)ctx->regs.arg[2], &old, MASK_BYTES) != BH_OK)
        return result_of(-LINUX_EFAULT);
    return result_of(0);
}

static bh_operation_result_t return_from_handler(bh_syscall_ctx_t *ctx, bool with_info) {
    uint64_t mask = 0U;
    if (!ctx->frame || !linux_frame_leave(ctx->thread, ctx->frame, with_info, &mask)) {
        /* There is no place to which the program could return */
        if (!raise_fault(ctx->thread, LINUX_SIGSEGV, LINUX_SI_KERNEL, 0U))
            end_program(ctx->thread, LINUX_SIGSEGV);
        return result_of(0);
    }
    set_mask(ctx->thread, mask);
    /* The register has what it had when the signal arrived */
    return result_of((long)arch_trap_get_syscall_return(ctx->frame));
}

bh_operation_result_t linux_sys_rt_sigreturn(bh_syscall_ctx_t *ctx) {
    return return_from_handler(ctx, true);
}

#if defined(__arm__)
bh_operation_result_t linux_sys_sigreturn(bh_syscall_ctx_t *ctx) {
    return return_from_handler(ctx, false);
}
#endif

bh_operation_result_t linux_sys_rt_sigpending(bh_syscall_ctx_t *ctx) {
    uint64_t pending = 0U;
    linux_signals_t *signals = signals_of(ctx->process);
    if (ctx->regs.arg[1] > MASK_BYTES) return result_of(-LINUX_EINVAL);
    if (signals) {
        spin_lock(&signals->lock);
        pending = (signals->pending | *word_of(ctx->thread, LINUX_THREAD_PENDING)) &
                  read_word(ctx->thread, LINUX_THREAD_SIGNAL_MASK);
        spin_unlock(&signals->lock);
    }
    return result_of(bh_copy_to_user((void *)ctx->regs.arg[0], &pending, ctx->regs.arg[1]) == BH_OK
                         ? 0 : -LINUX_EFAULT);
}

long linux_mask_for_call(bh_syscall_ctx_t *ctx, uintptr_t address, uintptr_t size) {
    uint64_t mask = 0U;
    if (address == 0U) return 0;
    const long failed = read_mask(&mask, address, size);
    if (failed != 0) return failed;
    *word_of(ctx->thread, LINUX_THREAD_KEPT_MASK) = read_word(ctx->thread, LINUX_THREAD_SIGNAL_MASK);
    *word_of(ctx->thread, LINUX_THREAD_KEEPS_MASK) = 1U;
    set_mask(ctx->thread, mask);
    return 0;
}

long linux_mask_after_call(bh_syscall_ctx_t *ctx, long result) {
    /* If a signal waits, the kept mask comes back after its handler */
    if (*word_of(ctx->thread, LINUX_THREAD_KEEPS_MASK) != 0U && result != -LINUX_EINTR) {
        *word_of(ctx->thread, LINUX_THREAD_KEEPS_MASK) = 0U;
        set_mask(ctx->thread, *word_of(ctx->thread, LINUX_THREAD_KEPT_MASK));
    }
    return result;
}

bh_operation_result_t linux_sys_pause(bh_syscall_ctx_t *ctx) {
    (void)linux_sleep_or_signal(WAIT_NO_END);
    return result_of(linux_interrupted(ctx, LINUX_REPEAT_UNHANDLED));
}

bh_operation_result_t linux_sys_rt_sigsuspend(bh_syscall_ctx_t *ctx) {
    if (ctx->regs.arg[0] == 0U) return result_of(-LINUX_EFAULT);
    const long failed = linux_mask_for_call(ctx, ctx->regs.arg[0], ctx->regs.arg[1]);
    return failed != 0 ? result_of(failed) : linux_sys_pause(ctx);
}

static bool take_awaited(bh_thread_t *thread, linux_signals_t *signals, uint64_t wanted,
                         uint64_t awaited, linux_signal_info_t *info) {
    spin_lock(&signals->lock);
    const bool taken = take(signals, thread, wanted, info);
    /* It got one, or gives up. The others that it awaited may have another taker. */
    const bool ends = taken || awaited == 0U;
    const uint64_t left = ends ? signals->pending & read_word(thread, LINUX_THREAD_AWAITED) &
                                     read_word(thread, LINUX_THREAD_SIGNAL_MASK)
                               : 0U;
    write_word(thread, LINUX_THREAD_AWAITED, ends ? 0U : awaited);
    spin_unlock(&signals->lock);
    pass_on_blocked(thread, signals, left);
    return taken;
}

bh_operation_result_t linux_sys_rt_sigtimedwait(bh_syscall_ctx_t *ctx) {
    uint64_t wanted = 0U;
    uint64_t end = WAIT_NO_END;
    long failed = read_mask(&wanted, ctx->regs.arg[0], ctx->regs.arg[3]);
    if (failed != 0) return result_of(failed);
    wanted &= ~ALWAYS;
    if (ctx->regs.arg[2] != 0U) {
        uint64_t length = 0U;
        failed = linux_read_time(ctx, ctx->regs.arg[2], &length);
        if (failed != 0) return result_of(failed);
        const uint64_t now = bh_ktime_now();
        end = length > UINT64_MAX - now ? WAIT_NO_END : now + length;
    }
    linux_process_state_t *state = linux_get_or_create_process_state(ctx->process);
    if (!state) return result_of(-LINUX_ENOMEM);

    linux_signal_info_t info = {0};
    bool taken;
    bool more = true;
    while (!(taken = take_awaited(ctx->thread, &state->signals, wanted, more ? wanted : 0U,
                                  &info)) && more) {
        wait_set_t set;
        if (bh_ktime_now() >= end) {
            more = false; /* a last look, after which nobody sends it to this thread */
            continue;
        }
        wait_set_begin(&set, NULL, 0U);
        /* A signal that is awaited does not count as one that waits */
        if (wait_set_finish(&set, end) == K_ERR_INTERRUPTED && linux_signal_waits()) more = false;
    }
    if (!taken) return result_of(linux_signal_waits() ? -LINUX_EINTR : -LINUX_EAGAIN);
    if (ctx->regs.arg[1] != 0U) {
        uint8_t given[LINUX_SIGINFO_BYTES];
        linux_siginfo_write(given, &info);
        if (bh_copy_to_user((void *)ctx->regs.arg[1], given, sizeof(given)) != BH_OK)
            return result_of(-LINUX_EFAULT);
    }
    return result_of(info.number);
}

/* stack_t */
bh_operation_result_t linux_sys_sigaltstack(bh_syscall_ctx_t *ctx) {
    if (!ctx->frame) return result_of(-LINUX_ENOSYS);
    linux_stack_t next;
    if (ctx->regs.arg[0] != 0U &&
        bh_copy_from_user(&next, (const void *)ctx->regs.arg[0], sizeof(next)) != BH_OK)
        return result_of(-LINUX_EFAULT);
    const linux_stack_t old = linux_signal_stack(ctx->thread, ctx->frame->sp);
    if (ctx->regs.arg[0] != 0U) {
        /* A handler uses it now */
        if (old.size != 0U && old.flags != 0) return result_of(-LINUX_EPERM);
        const long failed = linux_signal_stack_set(ctx->thread, &next);
        if (failed != 0) return result_of(failed);
    }
    if (ctx->regs.arg[1] != 0U &&
        bh_copy_to_user((void *)ctx->regs.arg[1], &old, sizeof(old)) != BH_OK)
        return result_of(-LINUX_EFAULT);
    return result_of(0);
}

static linux_signal_info_t from_caller(const bh_syscall_ctx_t *ctx, int number, int code) {
    return (linux_signal_info_t){.number = number, .code = code,
                                 .sender = (int32_t)linux_program_number(ctx->process)};
}

/* Number 0 only asks whether there is somebody */
static long send_or_ask(bh_process_t *process, bh_thread_t *thread,
                        const linux_signal_info_t *info) {
    return info->number == 0 ? 0 : linux_signal_send(process, thread, info);
}

static bool is_number(uintptr_t number) { return number <= LINUX_SIGNALS; }

bh_operation_result_t linux_sys_kill(bh_syscall_ctx_t *ctx) {
    const long target = (long)(int32_t)ctx->regs.arg[0];
    if (!is_number(ctx->regs.arg[1])) return result_of(-LINUX_EINVAL);
    const linux_signal_info_t info = from_caller(ctx, (int)ctx->regs.arg[1], LINUX_SI_USER);
    if (!linux_get_or_create_process_state(ctx->process)) return result_of(-LINUX_ENOMEM);
    if (target > 0) {
        bh_process_t *process = linux_family_find(ctx->process, target);
        return result_of(process ? send_or_ask(process, NULL, &info) : -LINUX_ESRCH);
    }
    if (target == INT32_MIN) return result_of(-LINUX_ESRCH); /* it has no opposite */
    /* -1: all but the caller. 0: its group. Others: the group with that number. */
    const long group = target == 0 ? linux_group_number(ctx->process) : -target;
    long result = -LINUX_ESRCH;
    uint32_t cursor = 0U;
    bh_process_t *process;
    bool self = false;
    while ((process = linux_family_next(ctx->process, &cursor)) != NULL) {
        if (target == -1 ? process == ctx->process : linux_group_number(process) != group)
            continue;
        if (process == ctx->process) { /* last, because it may end the caller */
            self = true;
            continue;
        }
        const long sent = send_or_ask(process, NULL, &info);
        if (result != 0) result = sent;
    }
    if (self) {
        const long sent = send_or_ask(ctx->process, NULL, &info);
        if (result != 0) result = sent;
    }
    return result_of(result);
}

/* program 0: whichever has the thread */
static long send_to_thread(const bh_syscall_ctx_t *ctx, long program, long number, int signal) {
    const linux_signal_info_t info = from_caller(ctx, signal, LINUX_SI_TKILL);
    if (number <= 0 || program < 0) return -LINUX_EINVAL;
    if (!linux_get_or_create_process_state(ctx->process)) return -LINUX_ENOMEM;
    uint32_t cursor = 0U;
    bh_process_t *process;
    while ((process = linux_family_next(ctx->process, &cursor)) != NULL) {
        if (program != 0 && linux_program_number(process) != program) continue;
        uint32_t next = 0U;
        bh_thread_t *thread;
        while ((thread = process_next_thread(process->process_id, &next)) != NULL)
            if (linux_thread_number(thread) == number &&
                read_word(thread, LINUX_THREAD_STATE) != LINUX_THREAD_LEAVES)
                return send_or_ask(process, thread, &info);
    }
    return -LINUX_ESRCH;
}

bh_operation_result_t linux_sys_tkill(bh_syscall_ctx_t *ctx) {
    if (!is_number(ctx->regs.arg[1])) return result_of(-LINUX_EINVAL);
    return result_of(send_to_thread(ctx, 0, (long)(int32_t)ctx->regs.arg[0],
                                    (int)ctx->regs.arg[1]));
}

bh_operation_result_t linux_sys_tgkill(bh_syscall_ctx_t *ctx) {
    const long program = (long)(int32_t)ctx->regs.arg[0];
    if (!is_number(ctx->regs.arg[2]) || program <= 0) return result_of(-LINUX_EINVAL);
    return result_of(send_to_thread(ctx, program, (long)(int32_t)ctx->regs.arg[1],
                                    (int)ctx->regs.arg[2]));
}

bh_operation_result_t linux_sys_rt_sigqueueinfo(bh_syscall_ctx_t *ctx) {
    uint8_t given[LINUX_SIGINFO_BYTES];
    linux_signal_info_t info;
    if (!is_number(ctx->regs.arg[1])) return result_of(-LINUX_EINVAL);
    if (bh_copy_from_user(given, (const void *)ctx->regs.arg[2], sizeof(given)) != BH_OK)
        return result_of(-LINUX_EFAULT);
    if (!linux_get_or_create_process_state(ctx->process)) return result_of(-LINUX_ENOMEM);
    bh_process_t *process = linux_family_find(ctx->process, (long)(int32_t)ctx->regs.arg[0]);
    if (!process) return result_of(-LINUX_ESRCH);
    linux_siginfo_read(given, &info);
    info.number = (int32_t)ctx->regs.arg[1];
    /* Nobody else may look like the kernel, or like kill() */
    if ((info.code >= 0 || info.code == LINUX_SI_TKILL) && process != ctx->process)
        return result_of(-LINUX_EPERM);
    return result_of(send_or_ask(process, NULL, &info));
}
