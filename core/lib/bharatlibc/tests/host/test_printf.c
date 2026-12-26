#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdarg.h>
#include <string.h>

#include "check.h"
#include "reference.h"

static uint64_t g_random = 0x9E3779B97F4A7C15U;
static unsigned g_compared;

/* The same call with this library and with that of Linux. No printf attribute, because some
 * of the formats are built while the test runs. */
static void compare(const char *format, ...) {
    static char mine[6000];
    static char theirs[6000];
    static const size_t sizes[] = {sizeof(mine), 0U, 1U, 7U};
    for (unsigned i = 0; i < 4U; ++i) {
        memset(mine, 'x', sizeof(mine));
        memset(theirs, 'x', sizeof(theirs));
        va_list arguments;
        va_start(arguments, format);
        const int my_length = vsnprintf(mine, sizes[i], format, arguments);
        va_end(arguments);
        va_start(arguments, format);
        const int their_length = ref_vsnprintf(theirs, sizes[i], format, arguments);
        va_end(arguments);
        if (my_length != their_length || memcmp(mine, theirs, sizeof(mine)) != 0) {
            fprintf(stderr, "format \"%s\", size %zu:\n%d %.300s\n%d %.300s\n", format, sizes[i],
                    my_length, sizes[i] != 0U ? mine : "", their_length,
                    sizes[i] != 0U ? theirs : "");
            _Exit(1);
        }
        ++g_compared;
    }
}

/* Flags, width and precision, each with some chance, then the end of the format */
static const char *random_format(const char *end, bool has_hash, bool has_zero) {
    static char format[64];
    char *out = format;
    uint64_t bits = next_random(&g_random);
    *out++ = '%';
    if (bits & 1U) *out++ = '-';
    if (bits & 2U) *out++ = '+';
    if (bits & 4U) *out++ = ' ';
    if (has_hash && (bits & 8U)) *out++ = '#';
    if (has_zero && (bits & 16U)) *out++ = '0';
    bits >>= 5;
    if (bits & 1U) out += snprintf(out, 8, "%d", (int)(bits >> 8 & 31U) + 1);
    if (bits & 2U) out += snprintf(out, 8, ".%d", (int)(bits >> 16 & 31U));
    if ((bits & 6U) == 4U) *out++ = '.', *out++ = '0';
    strcpy(out, end);
    return format;
}

static void integers(void) {
    static const uint64_t special[] = {0U, 1U, 9U, 10U, 127U, 128U, 255U, 256U, 32767U, 32768U,
        65535U, INT32_MAX, (uint64_t)INT32_MIN, UINT32_MAX, INT64_MAX, (uint64_t)INT64_MIN,
        UINT64_MAX};
    static const char sizes[][3] = {"", "hh", "h", "l", "ll", "j", "z", "t"};
    for (unsigned i = 0; i < 21000U; ++i) {
        const uint64_t value = i % 4U == 0U ? special[i / 4U % 17U]
                                            : next_random(&g_random) >> (i % 64U);
        const char type = "diuoxX"[i % 6U];
        const unsigned size = (unsigned)(next_random(&g_random) % 8U);
        char end[4];
        snprintf(end, sizeof(end), "%s%c", sizes[size], type);
        const char *format = random_format(end, i % 6U >= 3U, true);
        if (size < 3U) {
            compare(format, (int)value);
        } else {
            compare(format, (long long)value);
        }
    }
}

static void doubles(void) {
    static const double special[] = {0.0, -0.0, 0.5, 1.5, 2.5, 0.05, 0.25, 0.125, 9.5, 99.5,
        999999.5, 0.0001, 0.00001, 0.00009999995, 123456.0, 1234567.0, 1e15, 1e16, 1e21, 1e22,
        1e23, 1e100, 1.7976931348623157e308, 2.2250738585072014e-308, 5e-324, 1.0 / 3.0, 0.1};
    for (unsigned i = 0; i < 21000U; ++i) {
        double value = special[i / 3U % 27U];
        if (i % 3U == 1U) {
            const uint64_t bits = next_random(&g_random); /* also infinity and NaN */
            memcpy(&value, &bits, sizeof(value));
        } else if (i % 3U == 2U) {
            /* Often exactly in the middle between two results */
            value = (double)(int64_t)(next_random(&g_random) % 2000000U - 1000000U) / 64.0;
        }
        const char type[2] = {"fFeEgG"[next_random(&g_random) % 6U], '\0'};
        /* glibc loses the zeros of %#g when rounding adds a digit, see zeros_of_g() */
        compare(random_format(type, (type[0] | 0x20) != 'g', true), value);
    }
    /* Every digit that a double can have */
    compare("%.1100f", 5e-324);
    compare("%.1100e", 2.2250738585072009e-308);
    compare("%.1100g", 2.2250738585072009e-308);
    compare("%.3f", 1.7976931348623157e308);
    compare("%.0f %.0f %.0f %#.0f", 0.5, 1.5, 2.5, 3.0);
    compare("%lf", 1.25);
    compare("%f", __builtin_inf());
    compare("%-8f|%+08F|", __builtin_inf(), -__builtin_inf());
    compare("%f", __builtin_nan(""));
}

static void texts(void) {
    compare("plain");
    compare("%%|%5c|%-5c|%c", 'a', 'b', 'c');
    compare("%s|%10s|%-10s|%.2s|%10.3s|%.0s", "one", "two", "three", "four", "fifteen", "six");
    compare("%.*s|%*s|%-*d|%*d|%.*d", 3, "abcdef", 8, "right", 6, 42, -6, 42, -1, 0);
    compare("%.3s", (const char[3]){'n', 'o', ' '}); /* no end of string */
    compare("%s", (const char *)NULL);
    compare("%p|%20p|%-20p|", (void *)&g_random, (void *)&g_random, (void *)&g_random);
    compare("%" PRId64 " %" PRIu64 " %" PRIx64 " %" PRIu32 " %" PRIdMAX " %" PRIuPTR,
            INT64_MIN, UINT64_MAX, UINT64_C(0xABCDEF0123456789), UINT32_MAX, INTMAX_MIN,
            UINTPTR_MAX);
    compare("%d %s %f %c %llu %d %d %d %d", 1, "2", 3.0, '4', 5ULL, 6, 7, 8, 9);
}

static void zeros_of_g(void) {
    char text[64];
    CHECK(snprintf(text, sizeof(text), "%#g|%#g|%#.3G|%#.0g", 999999.5, 0.0, 1.5, 9.5) > 0);
    CHECK(strcmp(text, "1.00000e+06|0.00000|1.50|1.e+01") == 0);
}

static void errors(void) {
    static const char *const wrong[] = {"%", "%5", "%y", "%n", "%a", "%Lf", "%ls", "%lc", "%hs",
                                        "%99999999999d", "%.99999999999d"};
    char text[32];
    for (unsigned i = 0; i < sizeof(wrong) / sizeof(wrong[0]); ++i) {
        const char *volatile format = wrong[i];
        errno = 0;
        CHECK(snprintf(text, sizeof(text), format, 0L, 0L) == -1);
        CHECK(errno == (i < 9U ? EINVAL : EOVERFLOW));
    }
    /* Longer than the result can say, and yet done at once */
    errno = 0;
    const char *volatile long_format = "%2147483647d%2147483647d";
    CHECK(snprintf(text, sizeof(text), long_format, 1, 2) == -1);
    CHECK(errno == EOVERFLOW);
    CHECK(snprintf(NULL, 0U, "%2147483647d", 1) == INT_MAX);
    CHECK(sprintf(text, "%s-%d", "fits", 7) == 6 && strcmp(text, "fits-7") == 0);
}

int main(void) {
    integers();
    doubles();
    texts();
    zeros_of_g();
    errors();
    printf("%u results are the same\n", g_compared);
    return 0;
}
