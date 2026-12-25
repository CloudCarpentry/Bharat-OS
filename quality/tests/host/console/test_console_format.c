#include <limits.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "console/console_format.h"

static int failures;

static void check(const char* expected, const char* fmt, ...) {
    char text[128];
    va_list ap;
    va_start(ap, fmt);
    const int length = console_vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    if (strcmp(text, expected) != 0 || length != (int)strlen(expected)) {
        printf("FAIL: \"%s\" gave \"%s\" (%d), expected \"%s\"\n", fmt, text, length, expected);
        failures++;
    }
}

int main(void) {
    check("-5 7 ff", "%d %u %x", -5, 7U, 255U);
    check("18446744073709551615", "%llu", ULLONG_MAX);
    check("-9", "%lld", -9LL);
    check("123456789a", "%lx", 0x123456789aUL);
    check("4096", "%zu", (size_t)4096);
    check("0x00000abc BEEF", "0x%08x %X", 0xabcU, 0xbeefU);
    check("100% %q", "100%% %q");

    /* A 64-bit value must not shift the values after it. This is the audit line of a refused capability. */
    check("pid=100 rights=0x800000000001 reason=-4 cpu=3", "pid=%u rights=0x%llx reason=%d cpu=%u", 100U,
          0x800000000001ULL, -4, 3U);

    if (failures == 0) {
        printf("All console format tests passed.\n");
    }
    return failures == 0 ? 0 : 1;
}
