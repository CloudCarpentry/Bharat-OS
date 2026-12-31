#include "trap/user_word.h"
#include "exception_table.h"

#include <stdbool.h>

kstatus_t arch_user_word_replace_nofault(uint32_t *word, uint32_t *expected, uint32_t value) {
    const uint32_t wanted = *expected;
    uint32_t found = 0U;
    uint32_t failed = 1U; /* stays so if the values differ */
    kstatus_t status = K_OK;
    uint64_t features;
    uint64_t pan = 0U;
    __asm__ __volatile__("mrs %0, id_aa64mmfr1_el1" : "=r"(features));
    const bool has_pan = ((features >> 20U) & 0xFU) != 0U;
    if (has_pan)
        __asm__ __volatile__(".arch_extension pan\n\tmrs %0, pan\n\tmsr pan, #0"
                             : "=r"(pan) :: "memory");
    __asm__ __volatile__(
        "1: ldaxr %w[found], [%[word]]\n"
        "   cmp %w[found], %w[wanted]\n"
        "   b.ne 3f\n"
        "2: stlxr %w[failed], %w[value], [%[word]]\n"
        "3:\n"
        ".section .fixup,\"ax\"\n"
        "4: mov %w[status], %[fault]\n"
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
        : [found] "=&r"(found), [failed] "+&r"(failed), [status] "+&r"(status)
        : [word] "r"(word), [wanted] "r"(wanted), [value] "r"(value), [fault] "i"(K_ERR_FAULT),
          [type] "i"(BH_EX_UACCESS_WR)
        : "memory", "cc");
    if (status != K_OK || failed != 0U) __asm__ __volatile__("clrex" ::: "memory");
    if (has_pan)
        __asm__ __volatile__(".arch_extension pan\n\tmsr pan, %0" :: "r"(pan) : "memory");
    if (status != K_OK) return status;
    *expected = found;
    return failed == 0U ? K_OK : K_ERR_AGAIN;
}
