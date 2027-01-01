#include "arch/arch_ext_state.h"

#include "sched/sched.h"
#include "trap/user_registers.h"
#include <slab.h>
#include <stddef.h>

#define CPACR_FPU_ACCESS (0xFU << 20) /* coprocessors 10 and 11, for programs too */
#define MVFR0_32_REGISTERS 2U

/* context_switch.S knows this layout */
struct arch_ext_state {
    uint64_t d[32];
    uint32_t fpscr;
    uint32_t reserved;
};
_Static_assert(offsetof(struct arch_ext_state, fpscr) == 256U, "context_switch.S");

/* 0, 16 or 32, the same on every CPU. The first CPU writes it before the others start. */
static uint32_t g_registers;

extern uint32_t arm32_fp_state_enable(void);
extern void arm32_fp_state_save(arch_ext_state_t *state, uint32_t registers);
extern void arm32_fp_state_restore(const arch_ext_state_t *state, uint32_t registers);

static const arch_ext_state_desc_t g_desc = {
    .size = sizeof(arch_ext_state_t),
    .align = 8,
    .flags = ARCH_EXT_FP_SIMD,
    .eager = true,
    .lazy_allowed = false,
};

/* Programs may use the registers. The kernel is built without them, so what a program left
 * there stays until the next thread switch. */
void arm32_fp_state_init_cpu(void) {
    uint32_t access;
    __asm__ volatile("mrc p15, 0, %0, c1, c0, 2" : "=r"(access));
    __asm__ volatile("mcr p15, 0, %0, c1, c0, 2\n\tisb" :: "r"(access | CPACR_FPU_ACCESS));
    __asm__ volatile("mrc p15, 0, %0, c1, c0, 2" : "=r"(access));
    if ((access & CPACR_FPU_ACCESS) != CPACR_FPU_ACCESS) return; /* a CPU without them */
    const uint32_t registers =
        (arm32_fp_state_enable() & 0xFU) == MVFR0_32_REGISTERS ? 32U : 16U;
    if (g_registers != registers) g_registers = registers;
}

const arch_ext_state_desc_t *arch_ext_state_desc(void) {
    return arch_ext_state_enabled() ? &g_desc : NULL;
}
bool arch_ext_state_enabled(void) { return g_registers != 0U; }

void arch_ext_state_boot_init(void) {
    /* hal_cpu_init() did it, as on every other CPU */
}

int arch_ext_state_thread_init(struct bh_thread *t) {
    if (!t || !t->cpu_context) return -1;
    if (!arch_ext_state_enabled()) return 0;
    /* All registers zero, which is also the usual rounding, without traps */
    arch_ext_state_t *state = (arch_ext_state_t *)kzalloc(sizeof(*state));
    if (!state) return -1;
    ((cpu_context_t *)t->cpu_context)->ext = state;
    return 0;
}

void arch_ext_state_thread_destroy(struct bh_thread *t) {
    if (!t || !t->cpu_context) return;
    cpu_context_t *context = (cpu_context_t *)t->cpu_context;
    kfree(context->ext);
    context->ext = NULL;
}

/* arch_context_switch calls these two with interrupts off. The state is always in memory
 * between them, so a thread can continue on another CPU. */
void arch_ext_state_context_switch_out(void *prev_ctx) {
    const cpu_context_t *context = (const cpu_context_t *)prev_ctx;
    if (context && context->ext) arm32_fp_state_save(context->ext, g_registers);
}

void arch_ext_state_context_switch_in(void *next_ctx) {
    const cpu_context_t *context = (const cpu_context_t *)next_ctx;
    if (context && context->ext) arm32_fp_state_restore(context->ext, g_registers);
}

bool arch_ext_state_handle_fault(struct bh_thread *t) {
    (void)t;
    return false; /* access is always on, so there is nothing to repair */
}

void arch_ext_state_save(struct bh_thread *t) { (void)t; }    /* the switch does it */
void arch_ext_state_restore(struct bh_thread *t) { (void)t; } /* the switch did it */
bool arch_ext_state_copy_current(struct bh_thread *to) {
    arch_ext_state_context_switch_out(to->cpu_context);
    return true;
}

size_t arch_ext_state_read_user(void *buffer) {
    arch_ext_state_t state = {0};
    if (!arch_ext_state_enabled()) return 0U;
    arm32_fp_state_save(&state, g_registers);
    __builtin_memcpy(buffer, &state, sizeof(state));
    return sizeof(state);
}

void arch_ext_state_write_user(void *buffer, size_t size) {
    arch_ext_state_t state;
    if (!arch_ext_state_enabled() || size != sizeof(state)) return;
    __builtin_memcpy(&state, buffer, sizeof(state));
    arm32_fp_state_restore(&state, g_registers);
}

void arch_kernel_fpu_begin(void) {}
void arch_kernel_fpu_end(void) {}
