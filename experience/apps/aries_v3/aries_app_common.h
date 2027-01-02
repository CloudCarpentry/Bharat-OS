#ifndef BHARAT_ARIES_APP_COMMON_H
#define BHARAT_ARIES_APP_COMMON_H

#include "console/console_core.h"
#include <stdint.h>

static inline void aries_log(const char *s) {
    if (!s) return;
    size_t n = 0U;
    while (s[n] != '\0') n++;
    console_write_raw(s, n);
}

static inline void aries_log_u32(uint32_t v) {
    char buf[12];
    int idx = 11;
    buf[idx] = '\0';
    if (v == 0U) {
        console_write_raw("0", 1U);
        return;
    }
    while (v > 0U && idx > 0) {
        buf[--idx] = (char)('0' + (v % 10U));
        v /= 10U;
    }
    console_write_raw(&buf[idx], (size_t)(11 - idx));
}

static inline void aries_log_i32(int32_t v) {
    if (v < 0) {
        console_write_raw("-", 1U);
        aries_log_u32((uint32_t)(-v));
    } else {
        aries_log_u32((uint32_t)v);
    }
}

#endif /* BHARAT_ARIES_APP_COMMON_H */
