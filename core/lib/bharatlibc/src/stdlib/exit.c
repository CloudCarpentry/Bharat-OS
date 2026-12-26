#include <bharat/bsys/backend.h>
#include <bharat/libc/start.h>
#include <stdlib.h>

#include "../bsys/lock.h"

#define MOST_FUNCTIONS 32U /* what the C standard asks for */

static bh_libc_lock_t g_lock;
static void (*g_functions[MOST_FUNCTIONS])(void);
static uint32_t g_count;

int atexit(void (*function)(void)) {
    bh_libc_lock(&g_lock);
    const int is_full = g_count == MOST_FUNCTIONS;
    if (!is_full) g_functions[g_count++] = function;
    bh_libc_unlock(&g_lock);
    return is_full ? -1 : 0;
}

/* Last one first. Such a function may call atexit() itself. */
void bh_libc_finish(void) {
    for (;;) {
        bh_libc_lock(&g_lock);
        void (*function)(void) = g_count != 0U ? g_functions[--g_count] : NULL;
        bh_libc_unlock(&g_lock);
        if (function == NULL) return;
        function();
    }
}

void _Exit(int status) {
    const bh_bsys_backend_ops_t *backend = bh_bsys_get_backend();
    if (backend != NULL && backend->process_exit != NULL) backend->process_exit(status);
    __builtin_trap(); /* a fault ends the program too */
}

void exit(int status) {
    bh_libc_finish();
    _Exit(status);
}

/* A fault, because it ends the whole program from any thread. The end of one thread could
 * leave the others waiting for a lock that it held. */
void abort(void) { __builtin_trap(); }

char *getenv(const char *name) {
    (void)name;
    return NULL;
}
