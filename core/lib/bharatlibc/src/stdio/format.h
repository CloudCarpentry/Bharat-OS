#ifndef BHARATLIBC_FORMAT_H
#define BHARATLIBC_FORMAT_H

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

/* Text on its way to a string or to a file. For a string, what does not fit is only counted.
 * For a file, the buffer is written whenever it is full. */
typedef struct {
    char *buffer;
    size_t capacity;
    size_t used;
    uint64_t total;
    FILE *file; /* NULL for a string */
} bh_output_t;

void bh_output_add(bh_output_t *output, const char *text, size_t length);
void bh_output_repeat(bh_output_t *output, char c, uint64_t count);
/* False, and errno is set, for a format that is wrong or not supported */
bool bh_format(bh_output_t *output, const char *format, va_list arguments);

/* In stdio.c: writes the buffer and empties it. After an error it only empties it. */
void bh_output_flush(bh_output_t *output);

#endif
