#include <bharat/runtime/runtime.h>
#include <bharat/uapi/init/bootstrap.h>
#include <bharat/uapi/syscall/bh_syscall_numbers.h>
#include <bharat/uapi/syscall_args.h>
#include <bharat/uapi/time/time.h>

#include "native_support.h"

static int sdk_native_syscall(long sysno, long arg1) {
    return (int)bh_native_syscall(sysno, arg1, 0, 0, 0, 0, 0);
}

int bh_native_sdk_console_write(const char *message, size_t length) {
    if (!message && length != 0U) return -1;
    size_t written = 0U;
    while (written < length) {
        int64_t result = bh_native_syscall(
            BH_SYS_WRITE, 1L, (long)(uintptr_t)(message + written),
            (long)(length - written), 0, 0, 0);
        if (result <= 0 || (size_t)result > length - written) return -1;
        written += (size_t)result;
    }
    return 0;
}

int bh_native_sdk_query_system(uint32_t *cpu_count) {
    if (!cpu_count) return -1;
    bharat_handle_t bootstrap = bharat_runtime_get_bootstrap_cap();
    if (bootstrap == BHARAT_INVALID_HANDLE) {
        const bharat_user_startup_t *startup = bharat_runtime_get_startup();
        if (startup) bootstrap = startup->bootstrap.bootstrap_cap;
    }
    if (bootstrap == BHARAT_INVALID_HANDLE) return -1;

    bh_system_info_t info = {0};
    info.version = BH_SYSTEM_INFO_ABI_VERSION;
    info.struct_size = sizeof(info);
    bharat_sys_cap_invoke_args_t args = {
        .cap_id = bootstrap,
        .opcode = BH_BOOTSTRAP_OP_QUERY_SYSTEM,
        .arg0 = 0U,
        .arg1 = (uintptr_t)&info,
    };
    int result = sdk_native_syscall(BH_SYS_CAPABILITY_INVOKE, (long)(uintptr_t)&args);
    if (result != 0) return result;
    *cpu_count = info.cpus != 0U ? info.cpus : 1U;
    return 0;
}

int bh_native_sdk_time_now(uint64_t *nanoseconds) {
    if (!nanoseconds) return -1;
    *nanoseconds = 0U;
    int64_t result = bh_native_syscall(
        BH_SYS_TIME_GET, (long)BH_CLOCK_MONOTONIC, (long)(uintptr_t)nanoseconds,
        0, 0, 0, 0);
    return result == 0 ? 0 : (int)result;
}

int bh_native_sdk_sleep_ticks(uint64_t ticks) {
    if (ticks == 0U) return 0;
    if (ticks > UINT32_MAX) ticks = UINT32_MAX;
    return sdk_native_syscall(BH_SYS_SCHED_SLEEP, (long)ticks);
}

void bh_native_sdk_process_exit(int32_t status) {
    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    if (startup) {
        bharat_sys_cap_invoke_args_t args = {
            .cap_id = startup->bootstrap.self_process_cap,
            .opcode = BH_PROCESS_OP_EXIT,
            .arg0 = (uint32_t)status,
            .arg1 = 0U,
        };
        (void)sdk_native_syscall(BH_SYS_CAPABILITY_INVOKE, (long)(uintptr_t)&args);
    }
    for (;;) {
        (void)bh_native_syscall(BH_SYS_THREAD_EXIT, (long)status, 0, 0, 0, 0, 0);
    }
}
