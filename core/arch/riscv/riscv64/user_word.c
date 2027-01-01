#include "trap/user_word.h"
#include "exception_table.h"

#define SSTATUS_SUM (1UL << 18) /* lets the kernel reach the memory of the program */

kstatus_t arch_user_word_replace_nofault(uint32_t *word, uint32_t *expected, uint32_t value) {
    const uint32_t wanted = *expected;
    uint32_t found = 0U;
    uint32_t failed = 1U; /* stays so if the values differ */
    kstatus_t status = K_OK;
    /* lr.w extends the sign, and the comparison is for the whole register */
    const long wanted_register = (int32_t)wanted;
    long found_register = 0;
    uintptr_t before;
    __asm__ __volatile__("csrrs %0, sstatus, %1" : "=r"(before) : "r"(SSTATUS_SUM) : "memory");
    __asm__ __volatile__(
        "1: lr.w.aqrl %[found], (%[word])\n"
        "   bne %[found], %[wanted], 3f\n"
        "2: sc.w.rl %[failed], %[value], (%[word])\n"
        "3:\n"
        ".section .fixup,\"ax\"\n"
        "4: li %[status], %[fault]\n"
        "   j 3b\n"
        ".previous\n"
        ".section __ex_table,\"a\"\n"
        "   .balign 4\n"
        "   .long 1b - .\n"
        "   .long 4b - .\n"
        "   .short %[type]\n"
        "   .short 0\n"
        "   .balign 4\n"
        "   .long 2b - .\n"
        "   .long 4b - .\n"
        "   .short %[type]\n"
        "   .short 0\n"
        ".previous\n"
        : [found] "=&r"(found_register), [failed] "+&r"(failed), [status] "+&r"(status)
        : [word] "r"(word), [wanted] "r"(wanted_register), [value] "r"(value),
          [fault] "i"(K_ERR_FAULT), [type] "i"(BH_EX_UACCESS_WR)
        : "memory");
    if ((before & SSTATUS_SUM) == 0U)
        __asm__ __volatile__("csrc sstatus, %0" :: "r"(SSTATUS_SUM) : "memory");
    found = (uint32_t)found_register;
    if (status != K_OK) return status;
    *expected = found;
    return failed == 0U ? K_OK : K_ERR_AGAIN;
}
