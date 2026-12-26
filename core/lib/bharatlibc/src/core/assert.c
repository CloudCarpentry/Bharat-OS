#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static bh_assert_hook_t g_assert_hook;

void bh_assert_set_hook(bh_assert_hook_t hook) { g_assert_hook = hook; }

void __assert_fail(const char *assertion, const char *file, unsigned int line,
                   const char *function) {
    if (g_assert_hook != NULL) g_assert_hook(assertion, file, (int)line);
    (void)fprintf(stderr, "%s:%u: %s: assertion failed: %s\n", file, line, function, assertion);
    abort();
}
