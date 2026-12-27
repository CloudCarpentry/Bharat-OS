#include <stdint.h>
#include <stddef.h>
#include <bharat/uapi/syscall_nr.h>
#include <bharat/uapi/syscall/bh_syscall.h>
#include <bharat/uapi/syscall_args.h>
#include <bharat/uapi/bootstrap/service_launch.h>

#include <bharat/uapi/init/bootstrap.h>
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/services/service_ids.h>
#include <thread_storage.h>

extern int main(int argc, char* argv[]);
void bh_libc_start(uint32_t process_cap);
void bh_libc_finish(void);

/* The C library has its own, which are linked if the program uses it, see bharat/libc/start.h */
__attribute__((weak)) void bh_libc_start(uint32_t process_cap) { (void)process_cap; }
__attribute__((weak)) void bh_libc_finish(void) {}

static int run_main(const void *argument) {
    const bharat_user_startup_t *startup = argument;
    bh_libc_start(startup ? (uint32_t)startup->bootstrap.self_process_cap : 0U);
    const int status = main(startup ? (int)startup->argc : 0,
                            startup ? (char **)startup->argv : NULL);
    bh_libc_finish();
    return status;
}

__attribute__((used))
void _start(const bharat_user_startup_t *startup) {
    bharat_runtime_init(startup);
    if (startup && startup->bootstrap.flags == BHARAT_SERVICE_NAMESVC) {
        bharat_runtime_log("NAMESVC_USER_ENTRY\n");
    }

    const int ret = bh_thread_storage_run(
        startup ? (uint32_t)startup->bootstrap.self_process_cap : 0U, run_main, startup);

    /* The program ends here, also if other threads of it still run */
    bharat_sys_cap_invoke_args_t exit_args = {
        .cap_id = startup ? (uint32_t)startup->bootstrap.self_process_cap : 0U,
        .opcode = BH_PROCESS_OP_EXIT, .arg0 = (uint32_t)ret};
    bharat_syscall(SYSCALL_CAPABILITY_INVOKE, (uintptr_t)&exit_args, 0, 0, 0, 0, 0);
    /* Without a capability to itself it can end only this thread */
    bharat_syscall(SYSCALL_THREAD_EXIT, ret, 0, 0, 0, 0, 0);

    while (1) {}
}

#if defined(__arm__) && !defined(__aarch64__)
__attribute__((weak)) void __aeabi_memcpy(void* dest, const void* src, size_t n) {
    size_t i;
    unsigned char* d = (unsigned char*)dest;
    const unsigned char* s = (const unsigned char*)src;
    for (i = 0; i < n; ++i) {
        d[i] = s[i];
    }
}

__attribute__((weak)) void __aeabi_memcpy4(void* dest, const void* src, size_t n) { __aeabi_memcpy(dest, src, n); }
__attribute__((weak)) void __aeabi_memcpy8(void* dest, const void* src, size_t n) { __aeabi_memcpy(dest, src, n); }

__attribute__((weak)) void __aeabi_memclr(void* dest, size_t n) {
    size_t i;
    unsigned char* d = (unsigned char*)dest;
    for (i = 0; i < n; ++i) {
        d[i] = 0;
    }
}

__attribute__((weak)) void __aeabi_memclr4(void* dest, size_t n) { __aeabi_memclr(dest, n); }
__attribute__((weak)) void __aeabi_memclr8(void* dest, size_t n) { __aeabi_memclr(dest, n); }
#endif
