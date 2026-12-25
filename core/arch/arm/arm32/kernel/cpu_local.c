#include <bharat/cpu_local.h>

/* TPIDRPRW: only privileged code can read it, unlike TPIDRURO. */
void arch_cpu_local_set(cpu_local_t *cl) {
    __asm__ volatile ("mcr p15, 0, %0, c13, c0, 4" :: "r"(cl));
}

cpu_local_t *arch_cpu_local_ptr(void) {
    cpu_local_t *cl;
    __asm__ volatile ("mrc p15, 0, %0, c13, c0, 4" : "=r"(cl));
    return cl;
}
