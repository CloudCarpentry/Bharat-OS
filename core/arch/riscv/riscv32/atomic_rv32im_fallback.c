/**
 * atomic_rv32im_fallback.c — Interrupt-safe single-core software atomics for RV32IM
 *
 * When compiled without the RISC-V 'A' extension (__riscv_atomic is undefined),
 * Clang/GCC emit calls to libatomic builtins (__atomic_{load,store,exchange,
 * compare_exchange,fetch_*}_{1,2,4}, __atomic_test_and_set).
 *
 * This file provides deterministic, interrupt-safe single-core implementations
 * using mstatus.MIE save/restore and memory barriers.
 */

#if !defined(__riscv_atomic)

#include "../include/riscv_priv.h"
#include <stdbool.h>
#include <stdint.h>

static inline uint32_t rv32im_irq_save(void) {
    uint32_t status;
    __asm__ volatile("csrrci %0, " RV_STATUS ", %1" : "=r"(status) : "K"(RV_STATUS_IE) : "memory");
    __asm__ volatile("fence rw, rw" ::: "memory");
    return status;
}

static inline void rv32im_irq_restore(uint32_t saved) {
    __asm__ volatile("fence rw, rw" ::: "memory");
    if (saved & RV_STATUS_IE) {
        __asm__ volatile("csrsi " RV_STATUS ", %0" : : "K"(RV_STATUS_IE) : "memory");
    }
}

uint8_t __atomic_load_1(const volatile void *ptr, int model) {
    (void)model;
    uint32_t s = rv32im_irq_save();
    uint8_t v = *(const volatile uint8_t *)ptr;
    rv32im_irq_restore(s);
    return v;
}

uint16_t __atomic_load_2(const volatile void *ptr, int model) {
    (void)model;
    uint32_t s = rv32im_irq_save();
    uint16_t v = *(const volatile uint16_t *)ptr;
    rv32im_irq_restore(s);
    return v;
}

uint32_t __atomic_load_4(const volatile void *ptr, int model) {
    (void)model;
    uint32_t s = rv32im_irq_save();
    uint32_t v = *(const volatile uint32_t *)ptr;
    rv32im_irq_restore(s);
    return v;
}

void __atomic_store_1(volatile void *ptr, uint8_t val, int model) {
    (void)model;
    uint32_t s = rv32im_irq_save();
    *(volatile uint8_t *)ptr = val;
    rv32im_irq_restore(s);
}

void __atomic_store_2(volatile void *ptr, uint16_t val, int model) {
    (void)model;
    uint32_t s = rv32im_irq_save();
    *(volatile uint16_t *)ptr = val;
    rv32im_irq_restore(s);
}

void __atomic_store_4(volatile void *ptr, uint32_t val, int model) {
    (void)model;
    uint32_t s = rv32im_irq_save();
    *(volatile uint32_t *)ptr = val;
    rv32im_irq_restore(s);
}

uint8_t __atomic_exchange_1(volatile void *ptr, uint8_t val, int model) {
    (void)model;
    uint32_t s = rv32im_irq_save();
    uint8_t old = *(volatile uint8_t *)ptr;
    *(volatile uint8_t *)ptr = val;
    rv32im_irq_restore(s);
    return old;
}

uint16_t __atomic_exchange_2(volatile void *ptr, uint16_t val, int model) {
    (void)model;
    uint32_t s = rv32im_irq_save();
    uint16_t old = *(volatile uint16_t *)ptr;
    *(volatile uint16_t *)ptr = val;
    rv32im_irq_restore(s);
    return old;
}

uint32_t __atomic_exchange_4(volatile void *ptr, uint32_t val, int model) {
    (void)model;
    uint32_t s = rv32im_irq_save();
    uint32_t old = *(volatile uint32_t *)ptr;
    *(volatile uint32_t *)ptr = val;
    rv32im_irq_restore(s);
    return old;
}

bool __atomic_compare_exchange_1(volatile void *ptr, void *expected, uint8_t desired,
                                 bool weak, int success_model, int failure_model) {
    (void)weak;
    (void)success_model;
    (void)failure_model;
    uint32_t s = rv32im_irq_save();
    uint8_t cur = *(volatile uint8_t *)ptr;
    uint8_t exp = *(uint8_t *)expected;
    bool ok = (cur == exp);
    if (ok) {
        *(volatile uint8_t *)ptr = desired;
    } else {
        *(uint8_t *)expected = cur;
    }
    rv32im_irq_restore(s);
    return ok;
}

bool __atomic_compare_exchange_2(volatile void *ptr, void *expected, uint16_t desired,
                                 bool weak, int success_model, int failure_model) {
    (void)weak;
    (void)success_model;
    (void)failure_model;
    uint32_t s = rv32im_irq_save();
    uint16_t cur = *(volatile uint16_t *)ptr;
    uint16_t exp = *(uint16_t *)expected;
    bool ok = (cur == exp);
    if (ok) {
        *(volatile uint16_t *)ptr = desired;
    } else {
        *(uint16_t *)expected = cur;
    }
    rv32im_irq_restore(s);
    return ok;
}

bool __atomic_compare_exchange_4(volatile void *ptr, void *expected, uint32_t desired,
                                 bool weak, int success_model, int failure_model) {
    (void)weak;
    (void)success_model;
    (void)failure_model;
    uint32_t s = rv32im_irq_save();
    uint32_t cur = *(volatile uint32_t *)ptr;
    uint32_t exp = *(uint32_t *)expected;
    bool ok = (cur == exp);
    if (ok) {
        *(volatile uint32_t *)ptr = desired;
    } else {
        *(uint32_t *)expected = cur;
    }
    rv32im_irq_restore(s);
    return ok;
}

#define DEFINE_FETCH_OP(SZ, TYPE, NAME, OP)                                        \
    TYPE __atomic_fetch_##NAME##_##SZ(volatile void *ptr, TYPE val, int model) {   \
        (void)model;                                                               \
        uint32_t s = rv32im_irq_save();                                            \
        TYPE old = *(volatile TYPE *)ptr;                                          \
        *(volatile TYPE *)ptr = (TYPE)(old OP val);                                \
        rv32im_irq_restore(s);                                                     \
        return old;                                                                \
    }

DEFINE_FETCH_OP(1, uint8_t, add, +)
DEFINE_FETCH_OP(1, uint8_t, sub, -)
DEFINE_FETCH_OP(1, uint8_t, or, |)
DEFINE_FETCH_OP(1, uint8_t, and, &)
DEFINE_FETCH_OP(1, uint8_t, xor, ^)

DEFINE_FETCH_OP(2, uint16_t, add, +)
DEFINE_FETCH_OP(2, uint16_t, sub, -)
DEFINE_FETCH_OP(2, uint16_t, or, |)
DEFINE_FETCH_OP(2, uint16_t, and, &)
DEFINE_FETCH_OP(2, uint16_t, xor, ^)

DEFINE_FETCH_OP(4, uint32_t, add, +)
DEFINE_FETCH_OP(4, uint32_t, sub, -)
DEFINE_FETCH_OP(4, uint32_t, or, |)
DEFINE_FETCH_OP(4, uint32_t, and, &)
DEFINE_FETCH_OP(4, uint32_t, xor, ^)

void bh_rv32im_atomic_load(unsigned int size, const volatile void *src, void *dest, int model) __asm__("__atomic_load");
void bh_rv32im_atomic_load(unsigned int size, const volatile void *src, void *dest, int model) {
    (void)model;
    uint32_t s = rv32im_irq_save();
    const volatile uint8_t *sp = (const volatile uint8_t *)src;
    uint8_t *dp = (uint8_t *)dest;
    for (unsigned int i = 0; i < size; i++) {
        dp[i] = sp[i];
    }
    rv32im_irq_restore(s);
}

void bh_rv32im_atomic_store(unsigned int size, volatile void *dest, const void *src, int model) __asm__("__atomic_store");
void bh_rv32im_atomic_store(unsigned int size, volatile void *dest, const void *src, int model) {
    (void)model;
    uint32_t s = rv32im_irq_save();
    volatile uint8_t *dp = (volatile uint8_t *)dest;
    const uint8_t *sp = (const uint8_t *)src;
    for (unsigned int i = 0; i < size; i++) {
        dp[i] = sp[i];
    }
    rv32im_irq_restore(s);
}

void bh_rv32im_atomic_exchange(unsigned int size, volatile void *ptr, const void *val, void *ret, int model) __asm__("__atomic_exchange");
void bh_rv32im_atomic_exchange(unsigned int size, volatile void *ptr, const void *val, void *ret, int model) {
    (void)model;
    uint32_t s = rv32im_irq_save();
    volatile uint8_t *p = (volatile uint8_t *)ptr;
    const uint8_t *vp = (const uint8_t *)val;
    uint8_t *rp = (uint8_t *)ret;
    for (unsigned int i = 0; i < size; i++) {
        rp[i] = p[i];
        p[i] = vp[i];
    }
    rv32im_irq_restore(s);
}

#endif /* !__riscv_atomic */
