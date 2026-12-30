#include "trap/user_word.h"

#include <stdbool.h>

#include "mm/user_range.h"
#include "sched/sched.h"

kstatus_t user_word_replace(uintptr_t address, uint32_t *expected, uint32_t value) {
    if (address == 0U || address % sizeof(uint32_t) != 0U || !expected) return K_ERR_INVALID_ARG;
    for (;;) {
        const bool away = sched_kernel_work_is_away();
        kstatus_t status = mm_user_range_validate_current(
            address, sizeof(uint32_t), BH_USER_ACCESS_READ | BH_USER_ACCESS_WRITE);
        if (status != K_OK) return status;
        status = arch_user_word_replace_nofault((uint32_t *)address, expected, value);
        /* As in copy_to_user_checked(): only at home does a fault prove anything */
        if (status != K_ERR_FAULT || !away) return status;
        const kstatus_t at_home = sched_begin_kernel_work();
        if (at_home != K_OK) return at_home;
    }
}
