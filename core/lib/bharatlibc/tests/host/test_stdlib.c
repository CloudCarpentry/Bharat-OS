#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <string.h>

#include "check.h"
#include "reference.h"

static uint64_t g_random = 0xDEADBEEFCAFEF00DU;

static void numbers(void) {
    static const char *const special[] = {"", " ", "-", "+", "0x", "0xg", "-0x", "0", "-0", "08",
        "0x1F", " \t\n42abc", "+-1", "2147483647", "2147483648", "9223372036854775807",
        "9223372036854775808", "-9223372036854775808", "-9223372036854775809",
        "18446744073709551615", "18446744073709551616", "-18446744073709551615",
        "99999999999999999999999", "zz", "-zz9 "};
    static const int bases[] = {0, 2, 8, 10, 16, 36, 1, 37, -1};
    char text[24];
    for (unsigned i = 0; i < 40000U; ++i) {
        const char *s = special[i / 9U % 25U];
        if (i >= 25U * 9U) {
            const unsigned length = (unsigned)(next_random(&g_random) % 23U);
            for (unsigned j = 0; j < length; ++j) {
                text[j] = " +-0x1789afzZ"[next_random(&g_random) % 13U];
            }
            text[length] = '\0';
            s = text;
        }
        const int base = bases[i % 9U];
        char *mine = NULL, *theirs = NULL;
        int error = 0;
#define SAME(function)                                                             \
        do {                                                                       \
            errno = 0;                                                             \
            const long long value = (long long)function(s, &mine, base);           \
            const int my_error = errno;                                            \
            CHECK(value == (long long)ref_##function(s, &theirs, base, &error));   \
            CHECK(my_error == error);                                              \
            CHECK(base == 1 || base > 36 || base < 0 || mine == theirs);           \
        } while (0)
        SAME(strtoll);
        SAME(strtoull);
        SAME(strtol);
    }
    CHECK(atoi(" -17x") == -17 && atol("5") == 5 && atoll("6") == 6);
    CHECK(abs(-3) == 3 && labs(-4) == 4 && llabs(-5) == 5);
    CHECK(div(-7, 2).quot == -3 && div(-7, 2).rem == -1 && ldiv(7, 2).rem == 1 &&
          lldiv(9, 4).quot == 2);
}

static void characters(void) {
    static int (*const mine[])(int) = {isalnum, isalpha, isblank, iscntrl, isdigit, isgraph,
        islower, isprint, ispunct, isspace, isupper, isxdigit, tolower, toupper};
    for (int c = -1; c < 256; ++c) {
        for (int i = 0; i < 14; ++i) {
            const int theirs = ref_isctype(i, c);
            CHECK(i < 12 ? (mine[i](c) != 0) == (theirs != 0) : mine[i](c) == theirs);
        }
    }
}

typedef struct { uint8_t bytes[7]; } odd_t;
static unsigned g_comparisons;

static int compare_first(const void *a, const void *b) {
    ++g_comparisons;
    return *(const uint8_t *)a - *(const uint8_t *)b;
}
static int compare_int(const void *a, const void *b) {
    ++g_comparisons;
    return (*(const int *)a > *(const int *)b) - (*(const int *)a < *(const int *)b);
}

static void sorting(void) {
    static int values[5000];
    static odd_t odd[300];
    for (unsigned kind = 0; kind < 5U; ++kind) {
        for (unsigned count = 0; count <= 5000U; count = count * 3U + 1U) {
            unsigned sum = 0, sorted_sum = 0;
            for (unsigned i = 0; i < count; ++i) {
                values[i] = kind == 0U ? (int)i : kind == 1U ? -(int)i : kind == 2U ? 7
                          : kind == 3U ? (int)(next_random(&g_random) % 10U)
                                       : (int)next_random(&g_random);
                sum += (unsigned)values[i] * (unsigned)values[i];
            }
            g_comparisons = 0;
            qsort(values, count, sizeof(int), compare_int);
            CHECK(g_comparisons <= 2U * count * 13U);
            for (unsigned i = 0; i < count; ++i) {
                CHECK(i == 0U || values[i - 1U] <= values[i]);
                sorted_sum += (unsigned)values[i] * (unsigned)values[i];
                const int *found = bsearch(&values[i], values, count, sizeof(int), compare_int);
                CHECK(found != NULL && *found == values[i]);
            }
            CHECK(sum == sorted_sum);
        }
    }
    const int missing = 8;
    for (int i = 0; i < 100; ++i) values[i] = 7 + 2 * i;
    CHECK(bsearch(&missing, values, 100U, sizeof(int), compare_int) == NULL);
    CHECK(bsearch(&missing, values, 0U, sizeof(int), compare_int) == NULL);
    for (unsigned i = 0; i < 300U; ++i) memset(odd[i].bytes, (int)(i * 37U % 256U), 7U);
    qsort(odd, 300U, sizeof(odd_t), compare_first);
    for (unsigned i = 0; i < 300U; ++i) {
        CHECK(i == 0U || odd[i - 1U].bytes[0] <= odd[i].bytes[0]);
        CHECK(memcmp(odd[i].bytes, odd[i].bytes + 1, 6U) == 0);
    }
}

static void write_a(void) { fputs("a", stderr); }
static void write_b(void) {
    fputs("b", stderr);
    CHECK(atexit(write_a) == 0); /* from such a function */
}
static void end_with_functions(void) {
    CHECK(atexit(write_a) == 0 && atexit(write_b) == 0);
    exit(7);
}
static void end_at_once(void) {
    CHECK(atexit(write_a) == 0);
    _Exit(8);
}
static void too_many(void) {
    for (unsigned i = 0; i < 32U; ++i) CHECK(atexit(write_a) == 0);
    exit(atexit(write_a) != 0 ? 9 : 0);
}

int main(void) {
    char errors[64];
    numbers();
    characters();
    sorting();
    CHECK(ref_run_process(end_with_functions, errors, sizeof(errors)) == 7);
    CHECK(strcmp(errors, "baa") == 0);
    CHECK(ref_run_process(end_at_once, errors, sizeof(errors)) == 8 && errors[0] == '\0');
    CHECK(ref_run_process(too_many, errors, sizeof(errors)) == 9);
    CHECK(ref_run_process(abort, errors, sizeof(errors)) == REF_FAULT);
    CHECK(getenv("PATH") == NULL);
    return 0;
}
