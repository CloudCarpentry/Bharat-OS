#include "arch/context_switch.h"
#include "arch/arch_ext_state.h"
#include <stddef.h>
#include <stdint.h>


// Compile-time assertions for struct layout matching context_switch.S offsets
_Static_assert(__builtin_offsetof(cpu_context_t, regs) == 0, "cpu_context_t.regs offset mismatch");
_Static_assert(__builtin_offsetof(cpu_context_t, pc) == 128, "cpu_context_t.pc offset mismatch");
_Static_assert(__builtin_offsetof(cpu_context_t, sp) == 136, "cpu_context_t.sp offset mismatch");

extern void arch_bh_thread_start_trampoline(void);

// d8-d15, which arch_context_switch pops from the incoming stack
#define CTX_FP_FRAME_SIZE 64U

static uint64_t prepare_fp_frame(uint64_t stack_top) {
  uint64_t *frame = (uint64_t *)(uintptr_t)(stack_top - CTX_FP_FRAME_SIZE);
  for (size_t i = 0; i < CTX_FP_FRAME_SIZE / sizeof(uint64_t); ++i) {
    frame[i] = 0U;
  }
  return stack_top - CTX_FP_FRAME_SIZE;
}

void arch_prepare_initial_context(cpu_context_t* ctx, void (*entry)(void), uint64_t stack_top) {
  if (!ctx) {
    return;
  }
  for (size_t i = 0; i < 16; ++i) {
    ctx->regs[i] = 0U;
  }

  // Align stack to 16 bytes
  stack_top &= ~0xFULL;

  // x19 (regs[0]) will hold the real entry point
  ctx->regs[0] = (uint64_t)(uintptr_t)entry;

  // Initial resume point is the bootstrap trampoline
  ctx->pc = (uint64_t)(uintptr_t)arch_bh_thread_start_trampoline;
  ctx->sp = prepare_fp_frame(stack_top);

  // Do not preload FP state here. Lazy path will trap on first use.
}

void arch_prepare_initial_context_arg(
    cpu_context_t *ctx,
    arch_thread_entry_arg_t entry,
    void *arg0,
    uintptr_t stack_top)
{
    if (!ctx) {
        return;
    }
    for (size_t i = 0; i < 16; ++i) {
        ctx->regs[i] = 0U;
    }

    // Align stack to 16 bytes
    stack_top &= ~0xFULL;

    // x19 (regs[0]) will hold the real entry point
    ctx->regs[0] = (uint64_t)(uintptr_t)entry;

    // x20 (regs[1]) will hold arg0
    ctx->regs[1] = (uint64_t)(uintptr_t)arg0;

    // Preserve DAIF state in regs[12] (offset 96)
    uint64_t daif_val;
    __asm__ volatile("mrs %0, daif" : "=r"(daif_val));
    ctx->regs[12] = daif_val;

    // Initial resume point is the bootstrap trampoline
    ctx->pc = (uint64_t)(uintptr_t)arch_bh_thread_start_trampoline;
    ctx->sp = prepare_fp_frame(stack_top);
}

