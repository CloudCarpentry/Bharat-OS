#include <arch/arch_ext_state.h>
#include "sched/sched.h"
#include "trap/user_registers.h"
#include "bharat/cpu_local.h"
#include "hal/hal.h"
#include <slab.h>
#include <stdint.h>
#include <stdbool.h>

#define RISCV_SSTATUS_FS_SHIFT 13
#define RISCV_SSTATUS_FS_MASK  (3UL << RISCV_SSTATUS_FS_SHIFT)
#define RISCV_SSTATUS_FS_OFF   (0UL << RISCV_SSTATUS_FS_SHIFT)
#define RISCV_SSTATUS_FS_INIT  (1UL << RISCV_SSTATUS_FS_SHIFT)
#define RISCV_SSTATUS_FS_CLEAN (2UL << RISCV_SSTATUS_FS_SHIFT)
#define RISCV_SSTATUS_FS_DIRTY (3UL << RISCV_SSTATUS_FS_SHIFT)

struct arch_ext_state {
    uint32_t flags;
    uint32_t state_flags;
    uint32_t owner_cpu;
    uint32_t reserved;
    uint64_t fpr[32];
    uint32_t fcsr;
    uint32_t pad0;
    void *rvv_blob;
    uint32_t rvv_len;
    uint32_t pad1;
};

static const arch_ext_state_desc_t g_desc = {
    .size = sizeof(arch_ext_state_t),
    .align = 16,
    .flags = ARCH_EXT_FP_SIMD,
    .eager = true,
    .lazy_allowed = false,
};

extern void riscv_fp_state_save(arch_ext_state_t *st);
extern void riscv_fp_state_restore(const arch_ext_state_t *st);

static inline uint64_t riscv_read_sstatus(void) {
    uint64_t v;
    __asm__ volatile("csrr %0, sstatus" : "=r"(v));
    return v;
}

static inline void riscv_write_sstatus(uint64_t v) {
    __asm__ volatile("csrw sstatus, %0" :: "r"(v) : "memory");
}

static inline void riscv_set_fs(uint64_t fs_bits) {
    uint64_t s = riscv_read_sstatus();
    s &= ~RISCV_SSTATUS_FS_MASK;
    s |= fs_bits;
    riscv_write_sstatus(s);
}

const arch_ext_state_desc_t *arch_ext_state_desc(void) { return &g_desc; }
bool arch_ext_state_enabled(void) { return true; }
void arch_ext_state_boot_init(void) { riscv_set_fs(RISCV_SSTATUS_FS_OFF); }

int arch_ext_state_thread_init(struct bh_thread *t) {
    if (!t || !t->cpu_context) return -1;
    cpu_context_t *ctx = (cpu_context_t *)t->cpu_context;

    arch_ext_state_t *st = (arch_ext_state_t *)kzalloc(sizeof(*st));
    if (!st) return -1;

    st->flags = ARCH_EXT_FP_SIMD;
    st->state_flags = ARCH_EXT_STATE_TRAP_ENABLED;
    st->owner_cpu = UINT32_MAX;
    ctx->ext = st;
    return 0;
}

void arch_ext_state_thread_destroy(struct bh_thread *t) {
    if (!t || !t->cpu_context) return;
    cpu_context_t *ctx = (cpu_context_t *)t->cpu_context;
    kfree(ctx->ext);
    ctx->ext = NULL;
}

/* arch_context_switch() saves nothing more: the scheduler calls save and restore. */
void arch_ext_state_context_switch_out(void *prev_ctx) { (void)prev_ctx; }
void arch_ext_state_context_switch_in(void *next_ctx) { (void)next_ctx; }

/* Programs have the unit on from the start, so nothing traps on first use. */
bool arch_ext_state_handle_fault(struct bh_thread *t) {
    (void)t;
    return false;
}

/* Only programs use these registers. In the kernel the unit is off, and a program's
 * registers stay in it across a trap that does not switch threads. */
static arch_ext_state_t *program_state(struct bh_thread *t) {
    if (!t || !t->cpu_context || !t->first_user_entry_valid) return NULL;
    return ((cpu_context_t *)t->cpu_context)->ext;
}

void arch_ext_state_save(struct bh_thread *t) {
    arch_ext_state_t *st = program_state(t);
    if (!st) return;
    riscv_set_fs(RISCV_SSTATUS_FS_DIRTY);
    riscv_fp_state_save(st);
    riscv_set_fs(RISCV_SSTATUS_FS_OFF);
}

void arch_ext_state_restore(struct bh_thread *t) {
    const arch_ext_state_t *st = program_state(t);
    if (!st) return;
    riscv_set_fs(RISCV_SSTATUS_FS_DIRTY);
    riscv_fp_state_restore(st);
    riscv_set_fs(RISCV_SSTATUS_FS_OFF);
}

bool arch_ext_state_copy_current(struct bh_thread *to) {
    arch_ext_state_save(to);
    return true;
}

#define USER_FCSR (32U * sizeof(uint64_t))
#define USER_BYTES (USER_FCSR + sizeof(uint64_t))

size_t arch_ext_state_read_user(void *buffer) {
    arch_ext_state_t state = {0};
    const uint64_t fcsr_and_zero = 0U;
    riscv_set_fs(RISCV_SSTATUS_FS_DIRTY);
    riscv_fp_state_save(&state);
    riscv_set_fs(RISCV_SSTATUS_FS_OFF);
    __builtin_memcpy(buffer, state.fpr, sizeof(state.fpr));
    __builtin_memcpy((uint8_t *)buffer + USER_FCSR, &fcsr_and_zero, sizeof(fcsr_and_zero));
    __builtin_memcpy((uint8_t *)buffer + USER_FCSR, &state.fcsr, sizeof(state.fcsr));
    return USER_BYTES;
}

void arch_ext_state_write_user(void *buffer, size_t size) {
    arch_ext_state_t state = {0};
    if (size != USER_BYTES) return;
    __builtin_memcpy(state.fpr, buffer, sizeof(state.fpr));
    __builtin_memcpy(&state.fcsr, (const uint8_t *)buffer + USER_FCSR, sizeof(state.fcsr));
    state.fcsr &= 0xFFU; /* rounding mode and flags; the rest is reserved */
    riscv_set_fs(RISCV_SSTATUS_FS_DIRTY);
    riscv_fp_state_restore(&state);
    riscv_set_fs(RISCV_SSTATUS_FS_OFF);
}

void arch_kernel_fpu_begin(void) {
    // Stub: Handle kernel FPU begin
}

void arch_kernel_fpu_end(void) {
    // Stub: Handle kernel FPU end
}
