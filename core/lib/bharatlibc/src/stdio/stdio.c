#include <bharat/bsys/backend.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

#include "../bsys/lock.h"
#include "format.h"

struct bh_file {
    uint32_t handle;
    bh_libc_lock_t lock;
    bool has_error;
};

static FILE g_stdout = {.handle = 1U};
static FILE g_stderr = {.handle = 2U};
FILE *const stdout = &g_stdout;
FILE *const stderr = &g_stderr;

/* False, and errno is set, if not everything could be written */
static bool write_all(FILE *file, const char *data, size_t length) {
    const bh_bsys_backend_ops_t *backend = bh_bsys_get_backend();
    while (length != 0U) {
        uint32_t written = 0;
        const uint32_t part = length < INT32_MAX ? (uint32_t)length : INT32_MAX;
        const int32_t status = backend == NULL ? -ENOSYS
                                               : backend->write(file->handle, data, part, &written);
        if (status != 0 || written == 0U) {
            file->has_error = true;
            errno = status != 0 ? -status : EIO;
            return false;
        }
        data += written;
        length -= written;
    }
    return true;
}

/* ---- Output through a buffer that lives as long as one call ---- */

typedef struct {
    bh_output_t output;
    bool had_error; /* of the file, before this call */
    char buffer[256];
} call_t;

static void start(call_t *call, FILE *file) {
    bh_libc_lock(&file->lock);
    call->output = (bh_output_t){
        .buffer = call->buffer, .capacity = sizeof(call->buffer), .file = file};
    call->had_error = file->has_error;
    file->has_error = false;
}

static bool finish(call_t *call) {
    FILE *file = call->output.file;
    bh_output_flush(&call->output);
    const bool is_good = !file->has_error;
    file->has_error |= call->had_error;
    bh_libc_unlock(&file->lock);
    return is_good;
}

void bh_output_flush(bh_output_t *output) {
    if (!output->file->has_error) (void)write_all(output->file, output->buffer, output->used);
    output->used = 0;
}

static int result_of(uint64_t total) {
    if (total <= INT_MAX) return (int)total;
    errno = EOVERFLOW;
    return -1;
}

/* ---- printf ---- */

int vfprintf(FILE *file, const char *format, va_list arguments) {
    call_t call;
    start(&call, file);
    const bool is_good = bh_format(&call.output, format, arguments);
    const int error = errno;
    if (!finish(&call)) return -1;
    if (is_good) return result_of(call.output.total);
    errno = error;
    return -1;
}

int vsnprintf(char *buffer, size_t size, const char *format, va_list arguments) {
    bh_output_t output = {.buffer = buffer, .capacity = size == 0U ? 0U : size - 1U};
    const bool is_good = bh_format(&output, format, arguments);
    if (size != 0U) buffer[output.used] = '\0';
    return is_good ? result_of(output.total) : -1;
}

int vprintf(const char *format, va_list arguments) { return vfprintf(stdout, format, arguments); }

int vsprintf(char *buffer, const char *format, va_list arguments) {
    /* The most that can follow the address without going past the end of memory */
    const size_t size = (size_t)(UINTPTR_MAX - (uintptr_t)buffer);
    return vsnprintf(buffer, size < INT_MAX ? size : (size_t)INT_MAX + 1U, format, arguments);
}

#define CALL(function, ...)                          \
    va_list arguments;                               \
    va_start(arguments, format);                     \
    const int result = function(__VA_ARGS__, arguments); \
    va_end(arguments);                               \
    return result

int printf(const char *format, ...) { CALL(vfprintf, stdout, format); }
int fprintf(FILE *file, const char *format, ...) { CALL(vfprintf, file, format); }
int snprintf(char *buffer, size_t size, const char *format, ...) {
    CALL(vsnprintf, buffer, size, format);
}
int sprintf(char *buffer, const char *format, ...) { CALL(vsprintf, buffer, format); }

/* ---- The rest ---- */

size_t fwrite(const void *data, size_t size, size_t count, FILE *file) {
    size_t length = 0;
    if (__builtin_mul_overflow(size, count, &length)) {
        errno = EOVERFLOW;
        return 0;
    }
    if (length == 0U) return 0;
    bh_libc_lock(&file->lock);
    const bool is_good = write_all(file, data, length);
    bh_libc_unlock(&file->lock);
    return is_good ? count : 0U;
}

int fputs(const char *s, FILE *file) {
    const size_t length = strlen(s);
    return fwrite(s, 1U, length, file) == length ? 0 : EOF;
}

int puts(const char *s) {
    call_t call;
    start(&call, stdout);
    bh_output_add(&call.output, s, strlen(s));
    bh_output_add(&call.output, "\n", 1U);
    return finish(&call) ? 0 : EOF;
}

int fputc(int c, FILE *file) {
    const unsigned char byte = (unsigned char)c;
    return fwrite(&byte, 1U, 1U, file) == 1U ? byte : EOF;
}
int putc(int c, FILE *file) { return fputc(c, file); }
int putchar(int c) { return fputc(c, stdout); }

void perror(const char *prefix) {
    const char *text = strerror(errno);
    if (prefix != NULL && *prefix != '\0') {
        (void)fprintf(stderr, "%s: %s\n", prefix, text);
    } else {
        (void)fprintf(stderr, "%s\n", text);
    }
}

int fflush(FILE *file) {
    (void)file;
    return 0;
}

int ferror(FILE *file) { return file->has_error ? 1 : 0; }
void clearerr(FILE *file) { file->has_error = false; }
