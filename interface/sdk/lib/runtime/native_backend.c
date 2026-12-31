#include <bharat/syscalls.h>

void bh_runtime_abort(void) {
    bharat_exit(-1);
    while (1) {}
}

void bh_runtime_debug_print(const char *msg) {
    if (!msg) return;
    int len = 0;
    while (msg[len]) len++;
    (void)bharat_write(1, msg, (size_t)len);
}
