#include <arch/cpu_relax.h>

extern void x86_tlb_serve_request(void) __attribute__((weak));

void arch_cpu_relax(void) {
    __asm__ volatile("pause" ::: "memory");
    /* The CPU this one waits for may itself be waiting for a TLB flush here. */
    if (x86_tlb_serve_request) {
        x86_tlb_serve_request();
    }
}
