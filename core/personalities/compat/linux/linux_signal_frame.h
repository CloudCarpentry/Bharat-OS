/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_LINUX_SIGNAL_FRAME_H
#define BHARAT_LINUX_SIGNAL_FRAME_H

#include "linux_signal.h"

/*
 * What a handler finds on its stack: siginfo_t and ucontext_t in the layout of each CPU. The
 * program can change them, and rt_sigreturn() continues with what is there then. So nothing of
 * it is trusted: the CPU gets only what a program may choose.
 */
#define LINUX_SIGINFO_BYTES 128U

void linux_siginfo_write(uint8_t out[LINUX_SIGINFO_BYTES], const linux_signal_info_t *info);
void linux_siginfo_read(const uint8_t in[LINUX_SIGINFO_BYTES], linux_signal_info_t *info);

/* Lets the program continue with the handler. mask is what rt_sigreturn() brings back. False if
 * the stack has no room, and then nothing has changed. */
bool linux_frame_enter(bh_thread_t *thread, trap_frame_t *frame, const linux_action_t *action,
                       const linux_signal_info_t *info, uint64_t mask, uintptr_t trampoline);
/* Continues where the signal arrived. False if the program must not continue like that. */
bool linux_frame_leave(bh_thread_t *thread, trap_frame_t *frame, bool with_info, uint64_t *mask);

/* The stack for handlers, as sigaltstack() has it */
typedef struct {
    uintptr_t base;
    int32_t flags;
    uintptr_t size;
} linux_stack_t;
linux_stack_t linux_signal_stack(const bh_thread_t *thread, uintptr_t sp);
/* 0, -LINUX_EINVAL or -LINUX_ENOMEM */
long linux_signal_stack_set(bh_thread_t *thread, const linux_stack_t *stack);

/* Code that calls rt_sigreturn(), for programs that bring none. Its size, or 0 if every program
 * of this CPU brings it. */
size_t linux_trampoline_code(const void **code);

#endif /* BHARAT_LINUX_SIGNAL_FRAME_H */
