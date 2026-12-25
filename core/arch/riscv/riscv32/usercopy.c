#include "trap/usercopy.h"
#include "kernel/status.h"
#include <stddef.h>
#include <stdint.h>

#define BH_EX_UACCESS_RD 2
#define BH_EX_UACCESS_WR 3

#if defined(BHARAT_RISCV_PRIV_MODE_M)
/*
 * Memory protection does not bind machine mode, so a plain access would let a
 * system call reach what the program cannot. With MPRV set and MPP zero (user) the
 * one load or store is checked with the program's own rights.
 */
#define BH_USER_ACCESS_ON "li t6, 0x20000\ncsrs mstatus, t6\n"
#define BH_USER_ACCESS_OFF "li t6, 0x20000\ncsrc mstatus, t6\n"
#define BH_USER_ACCESS_CLOBBER "t6",
#define BH_MSTATUS_MPP 0x1800UL

static uintptr_t user_access_prepare(void) {
    uintptr_t prev;
    __asm__ __volatile__("csrrc %0, mstatus, %1" : "=r"(prev) : "r"(BH_MSTATUS_MPP) : "memory");
    return prev;
}

static void user_access_finish(uintptr_t prev) {
    __asm__ __volatile__("csrs mstatus, %0" :: "r"(prev & BH_MSTATUS_MPP) : "memory");
}
#else
#define BH_USER_ACCESS_ON
#define BH_USER_ACCESS_OFF
#define BH_USER_ACCESS_CLOBBER
#define BH_SSTATUS_SUM (1UL << 18)

static uintptr_t user_access_prepare(void) {
    uintptr_t prev;
    __asm__ __volatile__("csrrs %0, sstatus, %1" : "=r"(prev) : "r"(BH_SSTATUS_SUM) : "memory");
    return prev;
}

static void user_access_finish(uintptr_t prev) {
    if ((prev & BH_SSTATUS_SUM) == 0) {
        __asm__ __volatile__("csrc sstatus, %0" :: "r"(BH_SSTATUS_SUM) : "memory");
    }
}
#endif

kstatus_t arch_copy_from_user_nofault(void *dst, const void *src, size_t len) {
    if (len == 0) return K_OK;

    uintptr_t prev_status = user_access_prepare();
    kstatus_t status = K_OK;
    size_t i = 0;
    for (; i < len; i++) {
        uint8_t val;
        __asm__ __volatile__(
            BH_USER_ACCESS_ON
            "1: lbu %0, 0(%2)\n"
            "2:\n"
            BH_USER_ACCESS_OFF
            ".section .fixup,\"ax\"\n"
            "3: li %1, %3\n"
            "   j 2b\n"
            ".previous\n"
            ".section __ex_table,\"a\"\n"
            "   .balign 4\n"
            "   .long 1b - .\n"
            "   .long 3b - .\n"
            "   .short %4\n"
            "   .short 0\n"
            ".previous\n"
            : "=r"(val), "+r"(status)
            : "r"((uintptr_t)src + i), "i"(K_ERR_FAULT), "i"(BH_EX_UACCESS_RD)
            : BH_USER_ACCESS_CLOBBER "memory"
        );
        if (status != K_OK) {
            break;
        }
        *((uint8_t *)dst + i) = val;
    }

    user_access_finish(prev_status);

    return status;
}

kstatus_t arch_copy_to_user_nofault(void *dst, const void *src, size_t len) {
    if (len == 0) return K_OK;

    uintptr_t prev_status = user_access_prepare();
    kstatus_t status = K_OK;
    size_t i = 0;
    for (; i < len; i++) {
        uint8_t val = *((const uint8_t *)src + i);
        __asm__ __volatile__(
            BH_USER_ACCESS_ON
            "1: sb %1, 0(%2)\n"
            "2:\n"
            BH_USER_ACCESS_OFF
            ".section .fixup,\"ax\"\n"
            "3: li %0, %3\n"
            "   j 2b\n"
            ".previous\n"
            ".section __ex_table,\"a\"\n"
            "   .balign 4\n"
            "   .long 1b - .\n"
            "   .long 3b - .\n"
            "   .short %4\n"
            "   .short 0\n"
            ".previous\n"
            : "+r"(status)
            : "r"(val), "r"((uintptr_t)dst + i), "i"(K_ERR_FAULT), "i"(BH_EX_UACCESS_WR)
            : BH_USER_ACCESS_CLOBBER "memory"
        );
        if (status != K_OK) {
            break;
        }
    }

    user_access_finish(prev_status);

    return status;
}
