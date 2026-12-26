#include <bharat/bsys/backend.h>
#include <errno.h>
#include <string.h>

#include "check.h"
#include "reference.h"

/* A console that takes a few bytes at a time, or fails */
static struct {
    char text[100000];
    uint32_t length;
    uint32_t most;
    uint32_t handle;
    uint32_t calls;
    int32_t status;
} g_console = {.most = 1000U};

static int32_t console_write(uint32_t handle, const void *data, uint32_t length,
                             uint32_t *written) {
    ++g_console.calls;
    if (g_console.status != 0) return g_console.status;
    if (length > g_console.most) length = g_console.most;
    CHECK(g_console.length + length < sizeof(g_console.text));
    memcpy(g_console.text + g_console.length, data, length);
    g_console.length += length;
    g_console.handle = handle;
    *written = length;
    return 0;
}

static bool wrote(uint32_t handle, const char *text) {
    const bool is_same = g_console.length == strlen(text) && g_console.handle == handle &&
                         memcmp(g_console.text, text, g_console.length) == 0;
    g_console.length = g_console.calls = 0U;
    return is_same;
}

/* Lines that are longer than the buffer of printf(), so that each needs several writes */
static void write_lines(void *argument, unsigned index) {
    (void)argument;
    for (unsigned i = 0; i < 20U; ++i) printf("%0600u\n", index);
}

int main(void) {
    const bh_bsys_backend_ops_t *system = bh_bsys_get_backend();
    bh_bsys_backend_ops_t console = *system;
    console.write = console_write;
    bh_bsys_register_backend(&console);

    CHECK(printf("one %d", 1) == 5 && g_console.calls == 1U && wrote(1U, "one 1"));
    CHECK(fprintf(stderr, "%s", "two") == 3 && wrote(2U, "two"));
    CHECK(puts("three") >= 0 && g_console.calls == 1U && wrote(1U, "three\n"));
    CHECK(fputs("four", stderr) >= 0 && wrote(2U, "four"));
    CHECK(putchar('5') == '5' && wrote(1U, "5"));
    CHECK(fputc(0xFF + 256, stdout) == 0xFF && wrote(1U, "\xFF"));
    CHECK(fwrite("sixsix", 3U, 2U, stdout) == 2U && wrote(1U, "sixsix"));
    CHECK(fwrite("", 0U, 2U, stdout) == 0U && g_console.calls == 0U);
    CHECK(fwrite("", SIZE_MAX, 2U, stdout) == 0U && errno == EOVERFLOW && g_console.calls == 0U);
    errno = ENOENT;
    perror("seven");
    CHECK(wrote(2U, "seven: No such file or directory\n"));

    g_console.most = 3U;
    CHECK(printf("a few bytes at a time") == 21 && wrote(1U, "a few bytes at a time"));
    CHECK(fwrite("0123456789", 1U, 10U, stdout) == 10U && wrote(1U, "0123456789"));

    /* A failure is reported, and stays until clearerr() */
    g_console.status = -EIO;
    errno = 0;
    CHECK(printf("%600d", 1) == -1 && errno == EIO && g_console.calls == 1U);
    CHECK(puts("x") == EOF && fputc('x', stdout) == EOF && fputs("x", stdout) == EOF);
    g_console.status = 0;
    CHECK(ferror(stdout) != 0 && ferror(stderr) == 0);
    CHECK(printf("again") == 5 && ferror(stdout) != 0);
    clearerr(stdout);
    CHECK(ferror(stdout) == 0 && fflush(stdout) == 0 && fflush(NULL) == 0);
    g_console.status = 0;
    g_console.most = 0U; /* neither an error nor progress */
    CHECK(printf("x") == -1 && errno == EIO);
    clearerr(stdout);

    /* Each line whole */
    g_console.most = 1000U;
    g_console.length = 0U;
    ref_run_threads(write_lines, NULL, 8U);
    CHECK(g_console.length == 8U * 20U * 601U);
    for (uint32_t line = 0; line < 8U * 20U; ++line) {
        const char *text = g_console.text + line * 601U;
        CHECK(text[600] == '\n' && strspn(text, "0") >= 599U);
    }
    bh_bsys_register_backend(system);
    return 0;
}
