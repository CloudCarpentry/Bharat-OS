#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdlib.h>

typedef struct {
    unsigned long long value; /* without the sign */
    bool is_negative;
    bool is_too_large; /* for any type */
} number_t;

static int digit_of(char c) {
    const int in_text = (unsigned char)c;
    if (isdigit(in_text)) return in_text - '0';
    if (isalpha(in_text)) return tolower(in_text) - 'a' + 10;
    return INT_MAX;
}

static number_t parse(const char *s, char **end, int base) {
    number_t number = {0};
    const char *after = s; /* where nothing was found */

    if (base < 0 || base == 1 || base > 36) {
        errno = EINVAL;
    } else {
        while (isspace((unsigned char)*s)) ++s;
        if (*s == '+' || *s == '-') number.is_negative = *s++ == '-';
        /* "0x" counts only with a digit after it. Otherwise the number is the 0. */
        if ((base == 0 || base == 16) && s[0] == '0' && (s[1] == 'x' || s[1] == 'X') &&
            digit_of(s[2]) < 16) {
            s += 2;
            base = 16;
        }
        if (base == 0) base = *s == '0' ? 8 : 10;
        for (; digit_of(*s) < base; after = ++s) {
            if (__builtin_mul_overflow(number.value, (unsigned)base, &number.value) ||
                __builtin_add_overflow(number.value, (unsigned)digit_of(*s), &number.value))
                number.is_too_large = true;
        }
    }
    if (end != NULL) *end = (char *)(__UINTPTR_TYPE__)after;
    return number;
}

/* most is the largest positive value of the type, and one less than its largest negative */
static long long to_signed(const char *s, char **end, int base, unsigned long long most) {
    const number_t number = parse(s, end, base);
    if (number.is_too_large || number.value > most + (number.is_negative ? 1U : 0U)) {
        errno = ERANGE;
        return number.is_negative ? -(long long)most - 1 : (long long)most;
    }
    return (long long)(number.is_negative ? 0U - number.value : number.value);
}

/* A minus sign is allowed, and wraps around in the type, as the C standard wants */
static unsigned long long to_unsigned(const char *s, char **end, int base,
                                      unsigned long long most) {
    const number_t number = parse(s, end, base);
    if (number.is_too_large || number.value > most) {
        errno = ERANGE;
        return most;
    }
    return number.is_negative ? 0U - number.value : number.value;
}

long strtol(const char *s, char **end, int base) {
    return (long)to_signed(s, end, base, LONG_MAX);
}

long long strtoll(const char *s, char **end, int base) {
    return to_signed(s, end, base, LLONG_MAX);
}

unsigned long strtoul(const char *s, char **end, int base) {
    return (unsigned long)to_unsigned(s, end, base, ULONG_MAX);
}

unsigned long long strtoull(const char *s, char **end, int base) {
    return to_unsigned(s, end, base, ULLONG_MAX);
}

int atoi(const char *s) { return (int)strtol(s, NULL, 10); }
long atol(const char *s) { return strtol(s, NULL, 10); }
long long atoll(const char *s) { return strtoll(s, NULL, 10); }

int abs(int value) { return value < 0 ? -value : value; }
long labs(long value) { return value < 0 ? -value : value; }
long long llabs(long long value) { return value < 0 ? -value : value; }

div_t div(int a, int b) { return (div_t){.quot = a / b, .rem = a % b}; }
ldiv_t ldiv(long a, long b) { return (ldiv_t){.quot = a / b, .rem = a % b}; }
lldiv_t lldiv(long long a, long long b) { return (lldiv_t){.quot = a / b, .rem = a % b}; }
