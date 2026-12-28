#include <arch/arch_ext_state.h>
#include "sched/sched.h"
#include "trap/user_registers.h"
#include "bharat/cpu_local.h"
#include "hal/hal.h"
#include <slab.h>
#include <stdint.h>
#include <stdbool.h>

#define ARM64_CPACR_EL1_FPEN_SHIFT 20
#define ARM64_CPACR_EL1_FPEN_MASK  (3UL << ARM64_CPACR_EL1_FPEN_SHIFT)
#define ARM64_CPACR_EL1_FPEN_TRAP_ALL  (0UL << ARM64_CPACR_EL1_FPEN_SHIFT)
#define ARM64_CPACR_EL1_FPEN_ENABLE    (3UL << ARM64_CPACR_EL1_FPEN_SHIFT)

struct arch_ext_state {
    uint32_t flags;
    uint32_t state_flags;
    uint32_t owner_cpu;
    uint32_t reserved;
    __attribute__((aligned(16))) uint8_t qregs[32 * 16];
    uint32_t fpsr;
    uint32_t fpcr;
    uint32_t pad0;
    uint32_t pad1;
};

static const arch_ext_state_desc_t g_desc = {
    .size = sizeof(arch_ext_state_t),
    .align = 16,
    .flags = ARCH_EXT_FP_SIMD,
    .eager = true,
    .lazy_allowed = false,
};

extern void arm64_fp_state_save(arch_ext_state_t *st);
extern void arm64_fp_state_restore(const arch_ext_state_t *st);

const arch_ext_state_desc_t *arch_ext_state_desc(void) { return &g_desc; }
bool arch_ext_state_enabled(void) { return true; }
/* Programs may use the registers. The kernel is built without them, so what a program left
 * there stays until the next thread switch. */
void arch_ext_state_boot_init(void) {
    uint64_t cpacr;
    __asm__ volatile("mrs %0, cpacr_el1" : "=r"(cpacr));
    cpacr &= ~ARM64_CPACR_EL1_FPEN_MASK;
    cpacr |= ARM64_CPACR_EL1_FPEN_ENABLE;
    __asm__ volatile("msr cpacr_el1, %0\nisb" :: "r"(cpacr) : "memory");
}

int arch_ext_state_thread_init(struct bh_thread *t) {
    if (!t || !t->cpu_context) return -1;
    cpu_context_t *ctx = (cpu_context_t *)t->cpu_context;

    arch_ext_state_t *st = (arch_ext_state_t *)kzalloc(sizeof(*st));
    if (!st) return -1;

    st->flags = ARCH_EXT_FP_SIMD;
    st->owner_cpu = UINT32_MAX;
    /* All registers zero, with FPCR and FPSR: a valid state for the first switch. */
    st->state_flags = ARCH_EXT_STATE_VALID;
    ctx->ext = st;
    return 0;
}

void arch_ext_state_thread_destroy(struct bh_thread *t) {
    if (!t || !t->cpu_context) return;
    cpu_context_t *ctx = (cpu_context_t *)t->cpu_context;
    kfree(ctx->ext);
    ctx->ext = NULL;
}

/* arch_context_switch calls these two with interrupts off. The state is always in memory
 * between them, so a thread can continue on another CPU. */
void arch_ext_state_context_switch_out(void *prev_ctx_void) {
    cpu_context_t *ctx = (cpu_context_t *)prev_ctx_void;
    if (ctx && ctx->ext) {
        arm64_fp_state_save(ctx->ext);
    }
}

void arch_ext_state_context_switch_in(void *next_ctx_void) {
    const cpu_context_t *ctx = (const cpu_context_t *)next_ctx_void;
    if (ctx && ctx->ext) {
        arm64_fp_state_restore(ctx->ext);
    }
}

bool arch_ext_state_handle_fault(struct bh_thread *t) {
    (void)t;
    return false; /* access is always on, so there is nothing to repair */
}

void arch_ext_state_save(struct bh_thread *t) {
    (void)t; /* arch_ext_state_context_switch_out() does it */
}

void arch_ext_state_restore(struct bh_thread *t) {
    (void)t; /* arch_ext_state_context_switch_in() did it */
}

bool arch_ext_state_copy_current(struct bh_thread *to) {
    arch_ext_state_context_switch_out(to->cpu_context);
    return true;
}

#define USER_VECTORS 16U /* where they begin */
#define USER_BYTES (USER_VECTORS + 32U * 16U)
_Static_assert(USER_BYTES <= ARCH_EXT_USER_BYTES, "the buffers have room");

size_t arch_ext_state_read_user(void *buffer) {
    arch_ext_state_t state;
    uint32_t *words = buffer;
    arm64_fp_state_save(&state);
    words[0] = state.fpsr;
    words[1] = state.fpcr;
    words[2] = words[3] = 0U;
    __builtin_memcpy((uint8_t *)buffer + USER_VECTORS, state.qregs, sizeof(state.qregs));
    return USER_BYTES;
}

void arch_ext_state_write_user(void *buffer, size_t size) {
    arch_ext_state_t state = {0};
    const uint32_t *words = buffer;
    if (size != USER_BYTES) return;
    state.fpsr = words[0];
    state.fpcr = words[1]; /* the CPU ignores bits that it does not have */
    __builtin_memcpy(state.qregs, (const uint8_t *)buffer + USER_VECTORS, sizeof(state.qregs));
    arm64_fp_state_restore(&state);
}

void arch_kernel_fpu_begin(void) {
}

void arch_kernel_fpu_end(void) {
}
