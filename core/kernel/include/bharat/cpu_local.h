#ifndef BHARAT_CPU_LOCAL_H
#define BHARAT_CPU_LOCAL_H

#include <stdint.h>
#include <stddef.h>
#include "capability.h"
#include "sched/sched.h"
#include <hal/cpu_local.h>
#include "bharat/cpu_limits.h"

/* Forward declarations */
struct sched_rq;
struct capability_table;
struct bh_thread;

/* Opaque forward declarations for specific subsystems.
 * Real definitions will be in their respective headers.
 */

// We will use existing structs but forward declare or include them here.
// In Bharat-OS sched.c uses core_runqueue_t as the per core queue

// #include <bharat/pmm.h>
// #include <bharat/urpc.h>

// For now, let's use void* for runqueue if we don't expose core_runqueue_t in public headers,
// or we will rely on subsystem changes (e.g. sched.c defines its own internal struct but exposes a pointer).
// Actually, we can move `core_runqueue_t` to a private header or define it in sched.c and store a pointer here.
// Better yet, since CPU local struct needs the size to be inline (for performance without pointer indirection),
// we will have to expose core_runqueue_t.

// Let's create an opaque pointer array or simply include the right headers once we figure out where things live.

/* In a real implementation we define this structure */
typedef struct __attribute__((aligned(64))) cpu_local {
    struct cpu_local *self;           // Offset 0
    uintptr_t         kernel_stack;   // Offset 8
    uintptr_t         user_stack;     // Offset 16
    uint32_t          cpu_id;         // Offset 24
    // We will place a pointer for now, or the struct itself if we can refactor sched.h.
    sched_rq_t        runqueue;       // per-core, no lock needed
    struct bh_thread   *current;        // currently running thread
    struct bh_thread   *idle;           // per-core idle thread

    // Active address space
    uint64_t          current_as_id;
    address_space_t  *current_as;

    // CPU online state
    bool              is_online;

    // Per-core trace ring
    // To avoid circular dependency with trace/trace.h, we use void*
    // This is owner-local storage for this CPU's trace ring.
    // It is assigned once during CPU initialization and never re-bound.
    void* trace_ring;
} cpu_local_t;

/* Assembly reads and writes these fields by offset */
_Static_assert(offsetof(cpu_local_t, self) == 0U &&
               offsetof(cpu_local_t, kernel_stack) == sizeof(uintptr_t) &&
               offsetof(cpu_local_t, user_stack) == 2U * sizeof(uintptr_t) &&
               offsetof(cpu_local_t, cpu_id) == 3U * sizeof(uintptr_t),
               "offsets of cpu_local_t in assembly");

#define KERNEL_AS_ID 0

// Provide an array of locals for all CPUs.
extern cpu_local_t g_cpu_locals[MAX_CPUS] __attribute__((aligned(64)));

typedef cpu_local_t kernel_core_t;

void cpu_local_init(uint32_t cpu_id);



/* Architecture specific `this_cpu()` implementation */
static inline cpu_local_t *this_cpu(void) {
    return (cpu_local_t *)arch_cpu_local_ptr();
}

static inline kernel_core_t *this_kernel_core(void) {
    return (kernel_core_t *)this_cpu();
}

// Helpers for the current address space
static inline uint64_t core_current_as_id(void) {
    cpu_local_t* cpu = this_cpu();
    return cpu ? cpu->current_as_id : KERNEL_AS_ID;
}

#endif // BHARAT_CPU_LOCAL_H

/* Architecture-specific implementation for setting the current CPU local pointer */
void arch_cpu_local_set(cpu_local_t *cl);
