#ifndef BHARAT_USER_DEVICE_ORDER_H
#define BHARAT_USER_DEVICE_ORDER_H

/* What this program wrote to memory before is visible to a device before it sees a later
 * write to its registers. */
static inline void bh_device_publish(void) {
#if defined(__aarch64__)
    __asm__ volatile("dmb osh" ::: "memory");
#elif defined(__arm__)
    __asm__ volatile("dmb sy" ::: "memory");
#elif defined(__riscv)
    __asm__ volatile("fence iorw, iorw" ::: "memory");
#else
    __asm__ volatile("" ::: "memory"); /* x86 keeps this order */
#endif
}

#endif
