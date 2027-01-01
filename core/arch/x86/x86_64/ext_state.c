#include <arch/arch_ext_state.h>
#include "sched/sched.h"
#include "trap/user_registers.h"
#include <slab.h>

// Assembly-visible XSAVE policy knobs.
uint32_t g_x86_ext_state_use_xsave = 0;
uint32_t g_x86_ext_state_xcr0_lo = 0;
uint32_t g_x86_ext_state_xcr0_hi = 0;

static arch_ext_state_desc_t g_arch_ext_desc = {
    .size = 0,
    .align = 0,
    .flags = ARCH_EXT_NONE,
    .eager = true,
    .lazy_allowed = false
};

static inline uint64_t x86_read_xcr0(void) {
    uint32_t eax, edx;
    __asm__ volatile("xgetbv" : "=a"(eax), "=d"(edx) : "c"(0));
    return ((uint64_t)edx << 32) | eax;
}

/* Asks the CPU itself: what avx_init() in hal_cpu.c enabled is what a program can use, so it
 * is what a thread switch has to save. */
static bool x86_avx_enabled(void) {
    uint64_t cr4;
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    return (cr4 & (1ULL << 18)) != 0U && (x86_read_xcr0() & 0x4U) != 0U;
}

void arch_ext_state_boot_init(void) {
    // Baseline x87/SSE save area.
    g_arch_ext_desc.size = 512;
    g_arch_ext_desc.align = 64;
    g_arch_ext_desc.flags = ARCH_EXT_FP_SIMD;

    if (x86_avx_enabled()) {
        const uint64_t xcr0 = x86_read_xcr0();

        g_x86_ext_state_use_xsave = 1;
        g_x86_ext_state_xcr0_lo = (uint32_t)(xcr0 & 0xFFFFFFFFu);
        g_x86_ext_state_xcr0_hi = (uint32_t)(xcr0 >> 32);

        // Conservative, aligned XSAVE image reservation.
        g_arch_ext_desc.size = 1024;
        g_arch_ext_desc.flags |= ARCH_EXT_VECTOR;
    }
}

const arch_ext_state_desc_t *arch_ext_state_desc(void) {
    return &g_arch_ext_desc;
}

bool arch_ext_state_enabled(void) {
    return (g_arch_ext_desc.size > 0);
}

int arch_ext_state_thread_init(bh_thread_t *t) {
    const arch_ext_state_desc_t *d = arch_ext_state_desc();
    if (!d || d->size == 0) {
        ((cpu_context_t*)t->cpu_context)->ext = NULL;
        return 0;
    }

    void *mem = kmem_aligned_alloc(d->align, d->size);
    if (!mem) {
        return -1;
    }

    unsigned char *ptr = (unsigned char *)mem;
    for (size_t i = 0; i < d->size; i++) {
        ptr[i] = 0;
    }
    /* What FNINIT and a reset leave: every floating point exception masked */
    ptr[0] = 0x7FU; /* FCW 0x037F */
    ptr[1] = 0x03U;
    ptr[24] = 0x80U; /* MXCSR 0x1F80 */
    ptr[25] = 0x1FU;

    ((cpu_context_t*)t->cpu_context)->ext = (arch_ext_state_t *)mem;
    return 0;
}

void arch_ext_state_thread_destroy(bh_thread_t *t) {
    if (t && t->cpu_context) {
        cpu_context_t *ctx = (cpu_context_t*)t->cpu_context;
        if (ctx->ext) {
            kmem_aligned_free(ctx->ext);
            ctx->ext = NULL;
        }
    }
}

void arch_ext_state_save(bh_thread_t *t) {
    if (!t || !((cpu_context_t*)t->cpu_context)->ext) return;
}

void arch_ext_state_restore(bh_thread_t *t) {
    if (!t || !((cpu_context_t*)t->cpu_context)->ext) return;
}

bool arch_ext_state_copy_current(struct bh_thread *to) {
    void *state = ((cpu_context_t *)to->cpu_context)->ext;
    if (!state) return false;
    /* As in arch_context_switch() */
    if (g_x86_ext_state_use_xsave != 0U) {
        __asm__ volatile("xsave64 (%0)" :: "r"(state), "a"(g_x86_ext_state_xcr0_lo),
                         "d"(g_x86_ext_state_xcr0_hi) : "memory");
    } else {
        __asm__ volatile("fxsave64 (%0)" :: "r"(state) : "memory");
    }
    return true;
}

/* The XSAVE image: the FXSAVE one, a header, and the upper halves of YMM0 to YMM15 */
#define FXSAVE_BYTES 512U
#define MXCSR_OFFSET 24U
#define MXCSR_VALID 0xFFBFU /* on every CPU with SSE */
#define XSAVE_HEADER_BYTES 64U
#define XSAVE_AVX_BYTES (FXSAVE_BYTES + XSAVE_HEADER_BYTES + 256U)
_Static_assert(XSAVE_AVX_BYTES <= ARCH_EXT_USER_BYTES, "the buffers have room");

size_t arch_ext_state_read_user(void *buffer) {
    uint8_t image[ARCH_EXT_USER_BYTES] __attribute__((aligned(64)));
    const size_t size = g_x86_ext_state_use_xsave != 0U ? XSAVE_AVX_BYTES : FXSAVE_BYTES;
    __builtin_memset(image, 0, size); /* XSAVE leaves out what is in its first state */
    if (g_x86_ext_state_use_xsave != 0U) {
        __asm__ volatile("xsave64 (%0)" :: "r"(image), "a"(g_x86_ext_state_xcr0_lo),
                         "d"(g_x86_ext_state_xcr0_hi) : "memory");
    } else {
        __asm__ volatile("fxsave64 (%0)" :: "r"(image) : "memory");
    }
    __builtin_memcpy(buffer, image, size);
    return size;
}

void arch_ext_state_write_user(void *buffer, size_t size) {
    uint8_t image[ARCH_EXT_USER_BYTES] __attribute__((aligned(64)));
    uint32_t mxcsr;
    if (size < FXSAVE_BYTES) return;
    __builtin_memset(image, 0, sizeof(image));
    __builtin_memcpy(image, buffer, size < XSAVE_AVX_BYTES ? size : XSAVE_AVX_BYTES);
    __builtin_memcpy(&mxcsr, image + MXCSR_OFFSET, sizeof(mxcsr));
    mxcsr &= MXCSR_VALID;
    __builtin_memcpy(image + MXCSR_OFFSET, &mxcsr, sizeof(mxcsr));
    if (g_x86_ext_state_use_xsave == 0U) {
        __asm__ volatile("fxrstor64 (%0)" :: "r"(image) : "memory");
        return;
    }
    uint64_t *header = (uint64_t *)(void *)(image + FXSAVE_BYTES);
    const uint64_t enabled = ((uint64_t)g_x86_ext_state_xcr0_hi << 32) | g_x86_ext_state_xcr0_lo;
    header[0] = size < XSAVE_AVX_BYTES ? 3U : header[0] & enabled; /* 3: x87 and SSE */
    for (uint32_t i = 1U; i < XSAVE_HEADER_BYTES / sizeof(uint64_t); ++i) header[i] = 0U;
    __asm__ volatile("xrstor64 (%0)" :: "r"(image), "a"(g_x86_ext_state_xcr0_lo),
                     "d"(g_x86_ext_state_xcr0_hi) : "memory");
}

void arch_kernel_fpu_begin(void) {
}

void arch_kernel_fpu_end(void) {
}

bool arch_ext_state_handle_fault(struct bh_thread *t) {
    (void)t;
    return false;
}
