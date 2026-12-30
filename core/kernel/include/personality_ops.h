#pragma once

#include "trap_types.h"
#include "kernel/status.h"
#include <stddef.h>
#include <stdint.h>

struct bh_thread;
typedef struct bh_thread bh_thread_t;
struct bh_process;

/* What a program is told at its start. The strings follow each other, each with its 0: first the
 * arguments, then the environment. */
typedef struct personality_arguments {
    const char *strings;
    size_t size;
    uint32_t arguments;
    uint32_t environment;
} personality_arguments_t;

/* A program that is loaded and has not started */
typedef struct personality_start {
    const uint8_t *image;
    size_t image_size;
    uint64_t load_offset; /* from the addresses in the image to those in memory */
    uint64_t entry_point; /* in memory */
    const char *name;
    uint8_t *stack_page;  /* the kernel's view of the highest page of the stack */
    uintptr_t stack_page_va;
    size_t stack_page_size;
    /* The highest pages of the stack from stack_page downwards, or NULL for only that one */
    uint8_t *const *stack_pages;
    size_t stack_page_count;
    const personality_arguments_t *arguments; /* or NULL: only its name */
} personality_start_t;

// Forward declaration of trap_frame_t without typedef redefinition issues.
struct trap_frame;
typedef struct trap_frame trap_frame_t;

typedef struct personality_ops {
    long (*handle_syscall)(struct bh_thread *thread,
                           trap_frame_t *frame,
                           const trap_info_t *info);

    int (*handle_user_fault)(struct bh_thread *thread,
                             trap_frame_t *frame,
                             const trap_info_t *info);

    int (*map_fault_to_signal)(const trap_info_t *info);

    long (*normalize_syscall_return)(bh_operation_result_t result);

    /* Fills the stack that the program expects at its start, and returns its stack pointer.
     * Refuses an image that the personality cannot run, and with K_ERR_OVERFLOW arguments that
     * do not fit. */
    kstatus_t (*prepare_start)(const personality_start_t *start, uintptr_t *out_sp);

    /* A program with a higher limit for its priority still starts with this one, and raises its
     * threads itself. 0: it starts with its limit. */
    uint32_t start_priority;

    /* Lets a program that has not started begin the image of this capability, in its own CSpace,
     * under a name whose meaning the personality defines. NULL if its programs cannot. */
    kstatus_t (*offer_executable)(struct bh_process *process, const char *name, uint32_t cap);

    /* How a program that has not started is copied, as BH_COPY_*, and which ways it may choose
     * itself. The values are valid. NULL if its programs cannot copy themselves. */
    kstatus_t (*set_copy_strategy)(struct bh_process *process, uint32_t strategy, uint32_t choices);

    /* After thread_notify(), called by the thread itself in the kernel when it is about to go
     * back to its program, from a system call, a fault or an interrupt. The frame holds the
     * registers with which the program continues, and may be changed. May wait, and may end
     * the thread. NULL if the personality never calls thread_notify(). */
    void (*before_user_return)(struct bh_thread *thread, trap_frame_t *frame);

    /* The last thread of a program is gone. Closes what others may wait for. The program can
     * still be asked how it ended. Interrupts are off. */
    void (*threads_ended)(struct bh_process *process);

    /* Frees what the personality keeps for a program. All its threads have ended. May be
     * called again for the same program. */
    void (*process_ended)(struct bh_process *process);
} personality_ops_t;
