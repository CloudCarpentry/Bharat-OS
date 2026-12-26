#include <stdint.h>

/* What the compiler calls to divide 64-bit numbers on a 32-bit CPU, and all numbers on an
 * ARM CPU without a divide instruction. Programs are linked without the library of the
 * compiler that usually has these. Dividing by 0 gives 0 and leaves the dividend, as the
 * divide instruction of ARM does. */
#if __SIZEOF_POINTER__ == 4

#define HELPER __attribute__((weak))

#if defined(__arm__)
/* These return the quotient in r0, and the remainder in r1 if the name says so */
HELPER uint64_t __aeabi_uidivmod(uint32_t dividend, uint32_t divisor) {
    uint32_t quotient = 0U;
    uint32_t rest = 0U;
    if (divisor == 0U) return (uint64_t)dividend << 32;
    for (int bit = 31; bit >= 0; --bit) {
        const uint32_t carry = rest >> 31;
        rest = (rest << 1) | ((dividend >> bit) & 1U);
        if (carry != 0U || rest >= divisor) {
            rest -= divisor;
            quotient |= 1U << bit;
        }
    }
    return ((uint64_t)rest << 32) | quotient;
}
HELPER uint64_t __aeabi_idivmod(int32_t dividend, int32_t divisor) {
    const uint64_t both = __aeabi_uidivmod(dividend < 0 ? 0U - (uint32_t)dividend : (uint32_t)dividend,
                                           divisor < 0 ? 0U - (uint32_t)divisor : (uint32_t)divisor);
    const uint32_t quotient = (uint32_t)both;
    const uint32_t rest = (uint32_t)(both >> 32);
    return ((uint64_t)(dividend < 0 ? 0U - rest : rest) << 32) |
           ((dividend < 0) != (divisor < 0) ? 0U - quotient : quotient);
}
HELPER uint32_t __aeabi_uidiv(uint32_t dividend, uint32_t divisor) {
    return (uint32_t)__aeabi_uidivmod(dividend, divisor);
}
HELPER int32_t __aeabi_idiv(int32_t dividend, int32_t divisor) {
    return (int32_t)(uint32_t)__aeabi_idivmod(dividend, divisor);
}
#endif

/* Also called by the assembler code below */
uint64_t bh_divide64(uint64_t dividend, uint64_t divisor, uint64_t *remainder);
int64_t bh_divide64_signed(int64_t dividend, int64_t divisor, int64_t *remainder);

HELPER uint64_t bh_divide64(uint64_t dividend, uint64_t divisor, uint64_t *remainder) {
    uint64_t quotient = 0U;
    uint64_t rest = 0U;
    if ((dividend >> 32) == 0U && (divisor >> 32) == 0U && divisor != 0U) {
        *remainder = (uint32_t)dividend % (uint32_t)divisor;
        return (uint32_t)dividend / (uint32_t)divisor;
    }
    if (divisor == 0U) {
        *remainder = dividend;
        return 0U;
    }
    for (int bit = 63; bit >= 0; --bit) {
        const uint64_t carry = rest >> 63;
        rest = (rest << 1) | ((dividend >> bit) & 1U);
        if (carry != 0U || rest >= divisor) {
            rest -= divisor;
            quotient |= UINT64_C(1) << bit;
        }
    }
    *remainder = rest;
    return quotient;
}

static uint64_t absolute(int64_t value) {
    return value < 0 ? 0U - (uint64_t)value : (uint64_t)value;
}

/* The quotient is rounded towards 0, and the remainder has the sign of the dividend */
HELPER int64_t bh_divide64_signed(int64_t dividend, int64_t divisor, int64_t *remainder) {
    uint64_t rest;
    const uint64_t quotient = bh_divide64(absolute(dividend), absolute(divisor), &rest);
    *remainder = (int64_t)(dividend < 0 ? 0U - rest : rest);
    return (int64_t)((dividend < 0) != (divisor < 0) ? 0U - quotient : quotient);
}

#if defined(__arm__)
/* These return the quotient in r0 and r1, and the remainder in r2 and r3 */
#define DIVIDE_WITH_REMAINDER(name, function)                   \
    __asm__(".syntax unified\n"                                 \
            ".pushsection .text." name ",\"ax\",%progbits\n"    \
            ".balign 4\n"                                       \
            ".weak " name "\n"                                  \
            ".type " name ", %function\n" name ":\n"            \
            "    push {r11, lr}\n"                              \
            "    sub sp, sp, #16\n"                             \
            "    add r12, sp, #8\n"                             \
            "    str r12, [sp]\n"                               \
            "    bl " function "\n"                             \
            "    ldr r2, [sp, #8]\n"                            \
            "    ldr r3, [sp, #12]\n"                           \
            "    add sp, sp, #16\n"                             \
            "    pop {r11, pc}\n"                               \
            ".size " name ", . - " name "\n"                    \
            ".popsection\n")
DIVIDE_WITH_REMAINDER("__aeabi_uldivmod", "bh_divide64");
DIVIDE_WITH_REMAINDER("__aeabi_ldivmod", "bh_divide64_signed");
#endif

uint64_t __udivdi3(uint64_t dividend, uint64_t divisor);
uint64_t __umoddi3(uint64_t dividend, uint64_t divisor);
int64_t __divdi3(int64_t dividend, int64_t divisor);
int64_t __moddi3(int64_t dividend, int64_t divisor);

HELPER uint64_t __udivdi3(uint64_t dividend, uint64_t divisor) {
    uint64_t remainder;
    return bh_divide64(dividend, divisor, &remainder);
}
HELPER uint64_t __umoddi3(uint64_t dividend, uint64_t divisor) {
    uint64_t remainder;
    (void)bh_divide64(dividend, divisor, &remainder);
    return remainder;
}
HELPER int64_t __divdi3(int64_t dividend, int64_t divisor) {
    int64_t remainder;
    return bh_divide64_signed(dividend, divisor, &remainder);
}
HELPER int64_t __moddi3(int64_t dividend, int64_t divisor) {
    int64_t remainder;
    (void)bh_divide64_signed(dividend, divisor, &remainder);
    return remainder;
}

#else
typedef int bh_divide_is_not_needed_t;
#endif
