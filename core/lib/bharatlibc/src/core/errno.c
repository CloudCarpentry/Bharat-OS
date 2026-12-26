#include <errno.h>

/* Not _Thread_local: nothing sets up the memory for such variables in a native program */
static int g_errno;

int *__bh_libc_errno_location(void) { return &g_errno; }
