#pragma once

#include "trap_types.h"
#include "kernel/status.h"
#include <stddef.h>
#include <stdint.h>

struct bh_thread;
typedef struct bh_thread bh_thread_t;
struct bh_process;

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
     * Refuses an image that the personality cannot run. */
    kstatus_t (*prepare_start)(const personality_start_t *start, uintptr_t *out_sp);

    /* The last thread of a program is gone. Closes what others may wait for. The program can
     * still be asked how it ended. Interrupts are off. */
    void (*threads_ended)(struct bh_process *process);

    /* Frees what the personality keeps for a program. All its threads have ended. May be
     * called again for the same program. */
    void (*process_ended)(struct bh_process *process);
} personality_ops_t;
