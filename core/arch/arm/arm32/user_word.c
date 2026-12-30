#include "trap/user_word.h"
#include "exception_table.h"

/* There are no such instructions with the rights of the program. The caller has checked the address,
 * and a page that a program must not write is read-only for the kernel too. */
kstatus_t arch_user_word_replace_nofault(uint32_t *word, uint32_t *expected, uint32_t value) {
    const uint32_t wanted = *expected;
    uint32_t found = 0U;
    uint32_t failed = 1U; /* stays so if the values differ */
    kstatus_t status = K_OK;
    __asm__ __volatile__(
        "   dmb ish\n"
        "1: ldrex %[found], [%[word]]\n"
        "   cmp %[found], %[wanted]\n"
        "   bne 3f\n"
        "2: strex %[failed], %[value], [%[word]]\n"
        "3:\n"
        ".section .fixup,\"ax\"\n"
        "4: mov %[status], %[fault]\n"
        "   b 3b\n"
        ".previous\n"
        ".section __ex_table,\"a\"\n"
        "   .balign 4\n"
        "   .long 1b - .\n"
        "   .long 4b - .\n"
        "   .short %c[type]\n"
        "   .short 0\n"
        "   .balign 4\n"
        "   .long 2b - .\n"
        "   .long 4b - .\n"
        "   .short %c[type]\n"
        "   .short 0\n"
        ".previous\n"
        "   dmb ish\n"
        : [found] "=&r"(found), [failed] "+&r"(failed), [status] "+&r"(status)
        : [word] "r"(word), [wanted] "r"(wanted), [value] "r"(value), [fault] "i"(K_ERR_FAULT),
          [type] "i"(BH_EX_UACCESS_WR)
        : "memory", "cc");
    if (status != K_OK || failed != 0U) __asm__ __volatile__("clrex" ::: "memory");
    if (status != K_OK) return status;
    *expected = found;
    return failed == 0U ? K_OK : K_ERR_AGAIN;
}
