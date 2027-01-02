/*
 * atomic_rv32im_user.c - Single-core unprivileged atomic builtins for RV32IM userspace
 *
 * Used when compiling userspace libraries with -march=rv32im_zicsr (no 'A' extension).
 * Uses memory fences without privileged CSR accesses so it is safe in any privilege mode
 * on single-core RV32IM targets.
 */

#if !defined(__riscv_atomic)

#include <stdbool.h>
#include <stdint.h>

#define RV32IM_BARRIER() __asm__ volatile("fence rw, rw" ::: "memory")

#define DEF_ATOMIC_LOAD(N, T)                                     \
    T __atomic_load_##N(const volatile void *ptr, int model) {    \
        (void)model;                                              \
        RV32IM_BARRIER();                                         \
        T v = *(const volatile T *)ptr;                           \
        RV32IM_BARRIER();                                         \
        return v;                                                 \
    }

#define DEF_ATOMIC_STORE(N, T)                                    \
    void __atomic_store_##N(volatile void *ptr, T val, int model) { \
        (void)model;                                              \
        RV32IM_BARRIER();                                         \
        *(volatile T *)ptr = val;                                 \
        RV32IM_BARRIER();                                         \
    }

#define DEF_ATOMIC_EXCHANGE(N, T)                                 \
    T __atomic_exchange_##N(volatile void *ptr, T val, int model) { \
        (void)model;                                              \
        RV32IM_BARRIER();                                         \
        T old = *(volatile T *)ptr;                               \
        *(volatile T *)ptr = val;                                 \
        RV32IM_BARRIER();                                         \
        return old;                                               \
    }

#define DEF_ATOMIC_CAS(N, T)                                      \
    bool __atomic_compare_exchange_##N(volatile void *ptr, void *expected, \
                                       T desired, bool weak,      \
                                       int success_memorder, int failure_memorder) { \
        (void)weak; (void)success_memorder; (void)failure_memorder; \
        RV32IM_BARRIER();                                         \
        T cur = *(volatile T *)ptr;                               \
        T exp = *(T *)expected;                                   \
        if (cur == exp) {                                         \
            *(volatile T *)ptr = desired;                         \
            RV32IM_BARRIER();                                     \
            return true;                                          \
        }                                                         \
        *(T *)expected = cur;                                     \
        RV32IM_BARRIER();                                         \
        return false;                                             \
    }

#define DEF_ATOMIC_FETCH(OP_NAME, OP, N, T)                       \
    T __atomic_fetch_##OP_NAME##_##N(volatile void *ptr, T val, int model) { \
        (void)model;                                              \
        RV32IM_BARRIER();                                         \
        T old = *(volatile T *)ptr;                               \
        *(volatile T *)ptr = (T)(old OP val);                     \
        RV32IM_BARRIER();                                         \
        return old;                                               \
    }

DEF_ATOMIC_LOAD(1, uint8_t)
DEF_ATOMIC_LOAD(2, uint16_t)
DEF_ATOMIC_LOAD(4, uint32_t)

DEF_ATOMIC_STORE(1, uint8_t)
DEF_ATOMIC_STORE(2, uint16_t)
DEF_ATOMIC_STORE(4, uint32_t)

DEF_ATOMIC_EXCHANGE(1, uint8_t)
DEF_ATOMIC_EXCHANGE(2, uint16_t)
DEF_ATOMIC_EXCHANGE(4, uint32_t)

DEF_ATOMIC_CAS(1, uint8_t)
DEF_ATOMIC_CAS(2, uint16_t)
DEF_ATOMIC_CAS(4, uint32_t)

DEF_ATOMIC_FETCH(add, +, 1, uint8_t)
DEF_ATOMIC_FETCH(add, +, 2, uint16_t)
DEF_ATOMIC_FETCH(add, +, 4, uint32_t)

DEF_ATOMIC_FETCH(sub, -, 1, uint8_t)
DEF_ATOMIC_FETCH(sub, -, 2, uint16_t)
DEF_ATOMIC_FETCH(sub, -, 4, uint32_t)

DEF_ATOMIC_FETCH(and, &, 1, uint8_t)
DEF_ATOMIC_FETCH(and, &, 2, uint16_t)
DEF_ATOMIC_FETCH(and, &, 4, uint32_t)

DEF_ATOMIC_FETCH(or, |, 1, uint8_t)
DEF_ATOMIC_FETCH(or, |, 2, uint16_t)
DEF_ATOMIC_FETCH(or, |, 4, uint32_t)

DEF_ATOMIC_FETCH(xor, ^, 1, uint8_t)
DEF_ATOMIC_FETCH(xor, ^, 2, uint16_t)
DEF_ATOMIC_FETCH(xor, ^, 4, uint32_t)

#endif /* !__riscv_atomic */
