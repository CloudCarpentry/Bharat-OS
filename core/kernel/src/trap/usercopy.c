#include "trap/usercopy.h"
#include <stdbool.h>
#include "kernel/status.h"
#include "mm/user_range.h"
#include "sched/sched.h"

/**
 * Stage 1.5 Usercopy Hardening:
 * - NULL pointer rejection (when len > 0)
 * - Pointer + length overflow checks
 * - Max copy size enforcement
 * - User range validation
 * - Stage 2 (Adapter ready): validate against current process aspace/VMA/page permissions.
 */

#ifndef BH_USERCOPY_MAX_BYTES
#define BH_USERCOPY_MAX_BYTES 4096U
#endif


__attribute__((weak))
kstatus_t arch_copy_from_user_nofault(void *dst, const void *src, size_t len) {
    (void)dst; (void)src; (void)len;
    return K_ERR_UNSUPPORTED;
}

__attribute__((weak))
kstatus_t arch_copy_to_user_nofault(void *dst, const void *src, size_t len) {
    (void)dst; (void)src; (void)len;
    return K_ERR_UNSUPPORTED;
}

/*
 * On another CPU than the program's home, a page can go between the check and the copy: the home
 * replaces it, or takes away the right to write to it, while the program is copied. So a fault
 * there proves nothing. At home nothing comes in between.
 */
static bool may_repeat_at_home(kstatus_t copied, uintptr_t address, size_t len, uint32_t access) {
    return copied == K_ERR_FAULT && sched_kernel_work_is_away() &&
           sched_begin_kernel_work() == K_OK &&
           mm_user_range_validate_current(address, len, access) == K_OK;
}

kstatus_t copy_from_user_checked(void *dst, uintptr_t src, size_t len) {
    if (len == 0) return K_OK;
    if (!dst || src == 0) return K_ERR_INVALID_ARG;

    if (len > BH_USERCOPY_MAX_BYTES) return K_ERR_OVERFLOW;

    // Overflow check before range validation
    if (src > UINTPTR_MAX - len) return K_ERR_FAULT;

    // Range check (Stage 2 adapter)
    kstatus_t st = mm_user_range_validate_current(src, len, BH_USER_ACCESS_READ);
    if (st != K_OK) return st;

    st = arch_copy_from_user_nofault(dst, (const void *)src, len);
    if (may_repeat_at_home(st, src, len, BH_USER_ACCESS_READ))
        st = arch_copy_from_user_nofault(dst, (const void *)src, len);
    return st;
}

kstatus_t copy_to_user_checked(uintptr_t dst, const void *src, size_t len) {
    if (len == 0) return K_OK;
    if (dst == 0 || !src) return K_ERR_INVALID_ARG;

    if (len > BH_USERCOPY_MAX_BYTES) return K_ERR_OVERFLOW;

    // Overflow check before range validation
    if (dst > UINTPTR_MAX - len) return K_ERR_FAULT;

    // Range check (Stage 2 adapter)
    kstatus_t st = mm_user_range_validate_current(dst, len, BH_USER_ACCESS_WRITE);
    if (st != K_OK) return st;

    st = arch_copy_to_user_nofault((void *)dst, src, len);
    if (may_repeat_at_home(st, dst, len, BH_USER_ACCESS_WRITE))
        st = arch_copy_to_user_nofault((void *)dst, src, len);
    return st;
}

kstatus_t copy_user_string_checked(char *dst, uintptr_t src, size_t max_len) {
    if (max_len == 0) return K_OK;
    if (!dst || src == 0) return K_ERR_INVALID_ARG;

    size_t len = 0;
    while (len < max_len) {
        char c;
        kstatus_t st = copy_from_user_checked(&c, src + len, 1);
        if (st != K_OK) return st;

        dst[len] = c;
        if (c == '\0') return K_OK;
        len++;
    }

    if (len == max_len) {
        dst[max_len - 1] = '\0';
        return K_ERR_OVERFLOW;
    }

    return K_OK;
}
