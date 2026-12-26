#include "format.h"

#include <bharat/libc/config.h>
#include <errno.h>
#include <float.h>
#include <limits.h>
#include <string.h>

/* ---- Output ---- */

void bh_output_add(bh_output_t *output, const char *text, size_t length) {
    output->total += length;
    while (length != 0U) {
        if (output->used == output->capacity) {
            if (output->file == NULL) return;
            bh_output_flush(output);
        }
        const size_t room = output->capacity - output->used;
        const size_t part = length < room ? length : room;
        (void)memcpy(output->buffer + output->used, text, part);
        output->used += part;
        text += part;
        length -= part;
    }
}

void bh_output_repeat(bh_output_t *output, char c, uint64_t count) {
    output->total += count;
    while (count != 0U) {
        if (output->used == output->capacity) {
            if (output->file == NULL) return;
            bh_output_flush(output);
        }
        const size_t room = output->capacity - output->used;
        const size_t part = count < room ? (size_t)count : room;
        (void)memset(output->buffer + output->used, c, part);
        output->used += part;
        count -= part;
    }
}

/* ---- One conversion, such as %-8.3f ---- */

typedef struct {
    bool is_left;      /* - */
    bool has_plus;     /* + */
    bool has_space;    /* space */
    bool is_alternate; /* # */
    bool has_zeros;    /* 0 */
    int width;
    int precision; /* -1: none */
    unsigned size; /* bytes of an integer argument */
    char type;
} conversion_t;

/* Writes the prefix and what comes before the number. What comes after it is returned. */
static uint64_t start_field(bh_output_t *output, const conversion_t *conversion,
                            const char *prefix, uint64_t length, bool may_have_zeros) {
    const size_t prefix_length = strlen(prefix);
    const uint64_t all = prefix_length + length;
    const uint64_t width = (uint64_t)conversion->width;
    const uint64_t padding = width > all ? width - all : 0U;
    const bool has_zeros = conversion->has_zeros && may_have_zeros && !conversion->is_left;
    if (!conversion->is_left && !has_zeros) bh_output_repeat(output, ' ', padding);
    bh_output_add(output, prefix, prefix_length);
    if (has_zeros) bh_output_repeat(output, '0', padding);
    return conversion->is_left ? padding : 0U;
}

static void put_text(bh_output_t *output, const conversion_t *conversion, const char *text,
                     size_t length) {
    const uint64_t rest = start_field(output, conversion, "", length, false);
    bh_output_add(output, text, length);
    bh_output_repeat(output, ' ', rest);
}

static const char *sign_of(const conversion_t *conversion, bool is_negative) {
    if (is_negative) return "-";
    if (conversion->has_plus) return "+";
    return conversion->has_space ? " " : "";
}

static void put_integer(bh_output_t *output, const conversion_t *conversion, uint64_t value,
                        const char *prefix) {
    const char type = conversion->type;
    const unsigned base = type == 'o' ? 8U : type == 'x' || type == 'X' || type == 'p' ? 16U : 10U;
    const char *symbols = type == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
    char digits[22]; /* 2^64 in octal */
    size_t start = sizeof(digits);
    for (uint64_t rest = value; rest != 0U; rest /= base) digits[--start] = symbols[rest % base];

    const size_t count = sizeof(digits) - start;
    size_t minimum = conversion->precision < 0 ? 1U : (size_t)conversion->precision;
    if (type == 'o' && conversion->is_alternate && minimum <= count) minimum = count + 1U;
    if (type == 'o' && conversion->is_alternate && value == 0U && conversion->precision < 1) {
        minimum = 1U;
    }
    const size_t zeros = minimum > count ? minimum - count : 0U;
    const uint64_t after = start_field(output, conversion, prefix, (uint64_t)zeros + count,
                                       conversion->precision < 0);
    bh_output_repeat(output, '0', zeros);
    bh_output_add(output, digits + start, count);
    bh_output_repeat(output, ' ', after);
}

/* ---- Floating point: exact, and with integers only ---- */

/* A kernel may not let programs use the floating point registers, so no double is kept in
 * a variable here. What remains is copied as an integer. */

#if BH_LIBC_HAS_FLOAT_PRINTF

#define MANTISSA_BITS (DBL_MANT_DIG - 1)
#define MANTISSA_MASK ((UINT64_C(1) << MANTISSA_BITS) - 1U)
#define EXPONENT_BIAS (DBL_MAX_EXP - 1 + MANTISSA_BITS)
#define WORD_BASE 1000000000U /* 9 digits */
#define WORDS 86U             /* the most digits that a double has are 767 */

typedef struct {
    char digits[WORDS * 9U];
    int count; /* 0 for the number 0 */
    int point; /* the number is 0.digits * 10^point */
} decimal_t;

/* *words is a number with the lowest word first */
static size_t multiply(uint32_t *words, size_t count, uint32_t factor) {
    uint64_t carry = 0;
    for (size_t i = 0; i < count; ++i) {
        const uint64_t value = (uint64_t)words[i] * factor + carry;
        words[i] = (uint32_t)(value % WORD_BASE);
        carry = value / WORD_BASE;
    }
    for (; carry != 0U; carry /= WORD_BASE) words[count++] = (uint32_t)(carry % WORD_BASE);
    return count;
}

/* The number is mantissa * 2^exponent. For a negative exponent that is
 * mantissa * 5^-exponent / 10^-exponent, so the digits come from an integer in both cases. */
static void to_decimal(decimal_t *decimal, uint64_t mantissa, int exponent) {
    decimal->count = 0;
    decimal->point = 0;
    if (mantissa == 0U) return;
    const int zeros = __builtin_ctzll(mantissa);
    mantissa >>= zeros;
    exponent += zeros;

    uint32_t words[WORDS];
    size_t count = 0;
    for (; mantissa != 0U; mantissa /= WORD_BASE) {
        words[count++] = (uint32_t)(mantissa % WORD_BASE);
    }
    const uint32_t factor = exponent < 0 ? 5U : 2U;
    const int step = exponent < 0 ? 13 : 31; /* the most for which the power has 32 bits */
    for (int left = exponent < 0 ? -exponent : exponent; left > 0; left -= step) {
        uint32_t power = 1U;
        for (int i = 0; i < step && i < left; ++i) power *= factor;
        count = multiply(words, count, power);
    }

    for (size_t i = count; i-- != 0U;) {
        uint32_t divisor = WORD_BASE / 10U;
        for (uint32_t rest = words[i]; divisor != 0U; rest %= divisor, divisor /= 10U) {
            const char digit = (char)('0' + rest / divisor);
            if (digit != '0' || decimal->count != 0) decimal->digits[decimal->count++] = digit;
        }
    }
    decimal->point = decimal->count + (exponent < 0 ? exponent : 0);
}

/* Keeps that many digits. Exactly in the middle, the last digit becomes even. */
static void round_to(decimal_t *decimal, int64_t keep) {
    if (keep >= decimal->count) return;
    if (keep < 0) {
        decimal->count = 0;
        return;
    }
    const int kept = (int)keep;
    bool is_up = decimal->digits[kept] > '5';
    if (decimal->digits[kept] == '5') {
        for (int i = kept + 1; i < decimal->count && !is_up; ++i) is_up = decimal->digits[i] != '0';
        if (!is_up) is_up = kept != 0 && (decimal->digits[kept - 1] - '0') % 2 != 0;
    }
    decimal->count = kept;
    if (!is_up) return;
    int i = kept;
    while (i != 0 && decimal->digits[i - 1] == '9') decimal->digits[--i] = '0';
    if (i != 0) {
        ++decimal->digits[i - 1];
        return;
    }
    /* 999 became 1000 */
    decimal->digits[0] = '1';
    if (kept == 0) decimal->count = 1;
    ++decimal->point;
}

/* The digits from a place on, with zeros before the first and after the last one */
static void put_digits(bh_output_t *output, const decimal_t *decimal, int64_t from,
                       uint64_t count) {
    if (from < 0) {
        const uint64_t before = (uint64_t)-from < count ? (uint64_t)-from : count;
        bh_output_repeat(output, '0', before);
        from = 0;
        count -= before;
    }
    const uint64_t left = from < decimal->count ? (uint64_t)(decimal->count - from) : 0U;
    const uint64_t known = left < count ? left : count;
    if (known != 0U) bh_output_add(output, decimal->digits + from, (size_t)known);
    bh_output_repeat(output, '0', count - known);
}

static void put_double(bh_output_t *output, const conversion_t *conversion, uint64_t bits) {
    const char *sign = sign_of(conversion, bits >> 63 != 0U);
    const bool is_upper = conversion->type < 'a';
    const char type = (char)(conversion->type | 0x20);
    uint64_t mantissa = bits & MANTISSA_MASK;
    int exponent = (int)(bits >> MANTISSA_BITS & 0x7FFU);

    if (exponent == 0x7FF) {
        const char *text = mantissa != 0U ? is_upper ? "NAN" : "nan" : is_upper ? "INF" : "inf";
        const uint64_t after = start_field(output, conversion, sign, 3U, false);
        bh_output_add(output, text, 3U);
        bh_output_repeat(output, ' ', after);
        return;
    }
    if (exponent == 0) {
        exponent = 1;
    } else {
        mantissa |= MANTISSA_MASK + 1U;
    }
    decimal_t decimal;
    to_decimal(&decimal, mantissa, exponent - EXPONENT_BIAS);

    int64_t precision = conversion->precision < 0 ? 6 : conversion->precision;
    bool has_exponent = type == 'e';
    if (type == 'e') {
        round_to(&decimal, precision + 1);
    } else if (type == 'f') {
        round_to(&decimal, decimal.point + precision);
    } else {
        if (precision == 0) precision = 1;
        round_to(&decimal, precision);
        const int power = decimal.count == 0 ? 0 : decimal.point - 1;
        has_exponent = power < -4 || power >= precision;
        if (!conversion->is_alternate) {
            while (decimal.count != 0 && decimal.digits[decimal.count - 1] == '0') --decimal.count;
            precision = decimal.count == 0 ? 1 : decimal.count;
        }
        precision -= has_exponent ? 1 : power + 1;
        if (precision < 0) precision = 0;
    }

    int power = decimal.count == 0 ? 0 : decimal.point - 1;
    const uint64_t fraction = (uint64_t)precision;
    const bool has_point = precision != 0 || conversion->is_alternate;
    const uint64_t whole = has_exponent || decimal.count == 0 || decimal.point <= 0
                               ? 1U : (uint64_t)decimal.point;
    char suffix[5]; /* e-308 */
    size_t suffix_length = 0;
    if (has_exponent) {
        suffix[suffix_length++] = is_upper ? 'E' : 'e';
        suffix[suffix_length++] = power < 0 ? '-' : '+';
        if (power < 0) power = -power;
        if (power >= 100) suffix[suffix_length++] = (char)('0' + power / 100);
        suffix[suffix_length++] = (char)('0' + power / 10 % 10);
        suffix[suffix_length++] = (char)('0' + power % 10);
    }

    const uint64_t after = start_field(output, conversion, sign,
                                       whole + (has_point ? 1U : 0U) + fraction + suffix_length,
                                       true);
    /* Where the digits after the point start */
    const int64_t split = has_exponent ? 1 : decimal.count == 0 ? 0 : decimal.point;
    put_digits(output, &decimal, split - (int64_t)whole, whole);
    if (has_point) bh_output_add(output, ".", 1U);
    put_digits(output, &decimal, split, fraction);
    bh_output_add(output, suffix, suffix_length);
    bh_output_repeat(output, ' ', after);
}

#endif /* BH_LIBC_HAS_FLOAT_PRINTF */

/* ---- The format ---- */

static bool fail(int error) {
    errno = error;
    return false;
}

/* A number, or 0 if there is none. False if it is larger than an int. */
static bool parse_number(const char **format, int *value) {
    *value = 0;
    for (; **format >= '0' && **format <= '9'; ++*format) {
        if (__builtin_mul_overflow(*value, 10, value) ||
            __builtin_add_overflow(*value, **format - '0', value)) return false;
    }
    return true;
}

static bool parse_flag(char c, conversion_t *conversion) {
    switch (c) {
    case '-': conversion->is_left = true; return true;
    case '+': conversion->has_plus = true; return true;
    case ' ': conversion->has_space = true; return true;
    case '#': conversion->is_alternate = true; return true;
    case '0': conversion->has_zeros = true; return true;
    default: return false;
    }
}

static unsigned parse_size(const char **format) {
    const char c = **format;
    if (strchr("hljzt", c) == NULL || c == '\0') return sizeof(int);
    const bool is_twice = (c == 'h' || c == 'l') && (*format)[1] == c;
    *format += is_twice ? 2 : 1;
    switch (c) {
    case 'h': return is_twice ? sizeof(char) : sizeof(short);
    case 'l': return is_twice ? sizeof(long long) : sizeof(long);
    case 'j': return sizeof(intmax_t);
    case 'z': return sizeof(size_t);
    default: return sizeof(ptrdiff_t);
    }
}

/* A pointer to a va_list works the same whether the type is an array or not */
typedef struct {
    va_list list;
} arguments_t;

static uint64_t unsigned_argument(arguments_t *arguments, unsigned size) {
    if (size > sizeof(int)) return va_arg(arguments->list, unsigned long long);
    const unsigned value = va_arg(arguments->list, unsigned);
    return size == sizeof(int) ? value : value & ((1U << size * 8U) - 1U);
}

static int64_t signed_argument(arguments_t *arguments, unsigned size) {
    if (size > sizeof(int)) return va_arg(arguments->list, long long);
    const int value = va_arg(arguments->list, int);
    return size == sizeof(int) ? value : size == sizeof(short) ? (short)value : (signed char)value;
}

#if BH_LIBC_HAS_FLOAT_PRINTF
static uint64_t double_argument(arguments_t *arguments) {
    const union {
        double value;
        uint64_t bits;
    } argument = {.value = va_arg(arguments->list, double)};
    return argument.bits;
}
#endif

_Static_assert(sizeof(long) == sizeof(int) || sizeof(long) == sizeof(long long),
               "every integer argument is an int or a long long");

static bool put_conversion(bh_output_t *output, const char **format, arguments_t *arguments) {
    conversion_t conversion = {.precision = -1};
    while (parse_flag(**format, &conversion)) ++*format;
    if (**format == '*') {
        ++*format;
        const int width = va_arg(arguments->list, int);
        if (width == INT_MIN) return fail(EOVERFLOW);
        conversion.is_left |= width < 0;
        conversion.width = width < 0 ? -width : width;
    } else if (!parse_number(format, &conversion.width)) {
        return fail(EOVERFLOW);
    }
    if (**format == '.') {
        ++*format;
        if (**format == '*') {
            ++*format;
            const int precision = va_arg(arguments->list, int);
            conversion.precision = precision < 0 ? -1 : precision;
        } else if (!parse_number(format, &conversion.precision)) {
            return fail(EOVERFLOW);
        }
    }
    const char *size_text = *format;
    conversion.size = parse_size(format);
    const bool has_size = *format != size_text;
    conversion.type = **format;
    if (conversion.type != '\0') ++*format;

    switch (conversion.type) {
    case 'd':
    case 'i': {
        const int64_t value = signed_argument(arguments, conversion.size);
        put_integer(output, &conversion, value < 0 ? 0U - (uint64_t)value : (uint64_t)value,
                    sign_of(&conversion, value < 0));
        return true;
    }
    case 'u':
    case 'o':
    case 'x':
    case 'X': {
        const uint64_t value = unsigned_argument(arguments, conversion.size);
        const bool has_prefix = conversion.is_alternate && value != 0U;
        put_integer(output, &conversion, value, has_prefix && conversion.type == 'x' ? "0x" :
                                                has_prefix && conversion.type == 'X' ? "0X" : "");
        return true;
    }
    case 'p':
        if (has_size) return fail(EINVAL);
        put_integer(output, &conversion, (uintptr_t)va_arg(arguments->list, void *), "0x");
        return true;
    case 'c': {
        if (has_size) return fail(EINVAL);
        const char c = (char)va_arg(arguments->list, int);
        put_text(output, &conversion, &c, 1U);
        return true;
    }
    case 's': {
        if (has_size) return fail(EINVAL);
        const char *text = va_arg(arguments->list, const char *);
        if (text == NULL) text = "(null)";
        put_text(output, &conversion, text,
                 conversion.precision < 0 ? strlen(text)
                                          : strnlen(text, (size_t)conversion.precision));
        return true;
    }
#if BH_LIBC_HAS_FLOAT_PRINTF
    case 'f':
    case 'F':
    case 'e':
    case 'E':
    case 'g':
    case 'G':
        /* %lf is the same as %f */
        if (has_size && !(size_text[0] == 'l' && *format == size_text + 2)) return fail(EINVAL);
        put_double(output, &conversion, double_argument(arguments));
        return true;
#endif
    case '%':
        bh_output_add(output, "%", 1U);
        return true;
    default:
        return fail(EINVAL);
    }
}

bool bh_format(bh_output_t *output, const char *format, va_list list) {
    arguments_t arguments;
    va_copy(arguments.list, list);
    bool is_good = true;
    while (is_good && *format != '\0') {
        const size_t length = strcspn(format, "%");
        bh_output_add(output, format, length);
        format += length;
        if (*format == '%') {
            ++format;
            is_good = put_conversion(output, &format, &arguments);
        }
    }
    va_end(arguments.list);
    return is_good;
}
