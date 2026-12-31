#include "trap/user_word.h"
#include "exception_table.h"

kstatus_t arch_user_word_replace_nofault(uint32_t *word, uint32_t *expected, uint32_t value) {
    const uint32_t wanted = *expected;
    uint32_t found = wanted;
    kstatus_t status = K_OK;
    __asm__ __volatile__(
        "1: lock cmpxchgl %[value], (%[word])\n"
        "2:\n"
        ".section .fixup,\"ax\"\n"
        "3: movl %[fault], %[status]\n"
        "   jmp 2b\n"
        ".previous\n"
        ".section __ex_table,\"a\"\n"
        "   .balign 4\n"
        "   .long 1b - .\n"
        "   .long 3b - .\n"
        "   .short %c[type]\n"
        "   .short 0\n"
        ".previous\n"
        : [found] "+a"(found), [status] "+r"(status)
        : [word] "r"(word), [value] "r"(value), [fault] "i"(K_ERR_FAULT),
          [type] "i"(BH_EX_UACCESS_WR)
        : "memory", "cc");
    if (status != K_OK) return status;
    *expected = found;
    return found == wanted ? K_OK : K_ERR_AGAIN;
}
