#ifndef BHARAT_COMPUTE_CHECK_H
#define BHARAT_COMPUTE_CHECK_H

#include <stdint.h>

/*
 * Work that keeps many values in registers and gives the same result every time. A
 * program that is interrupted, preempted or moved to another CPU while it runs gets a
 * different result if any register was lost. Hardware floating point is included on the
 * architectures where programs may use it.
 */
static inline uint64_t bh_compute_checksum(void) {
    uint32_t a = 0x9E3779B9U, b = 0x243F6A88U, c = 0xB7E15162U, d = 0x6A09E667U;
#if defined(__x86_64__) || defined(__aarch64__) || (defined(__riscv) && __riscv_xlen == 64)
#define BH_COMPUTE_CHECK_FP 1
    double w = 1.0, x = 0.5, y = 0.25, z = 0.125;
#endif
    for (uint32_t i = 0; i < 20000U; ++i) {
        a = (a << 5 | a >> 27) + (b ^ i);
        b = (b << 9 | b >> 23) + (c ^ a);
        c = (c << 13 | c >> 19) + (d ^ b);
        d = (d << 18 | d >> 14) + (a ^ c);
#if defined(BH_COMPUTE_CHECK_FP)
        w = w * 0.75 + x;
        x = x * 0.5 + y;
        y = y * 0.875 + z;
        z = z * 0.25 + (double)(a & 0xFFU);
#endif
    }
    uint64_t sum = ((uint64_t)(a ^ c) << 32) | (b ^ d);
#if defined(BH_COMPUTE_CHECK_FP)
    union { double value; uint64_t bits; } u[4] = {{w}, {x}, {y}, {z}};
    for (uint32_t i = 0; i < 4U; ++i) sum ^= u[i].bits >> (i * 8U);
#endif
    return sum;
}

#endif
