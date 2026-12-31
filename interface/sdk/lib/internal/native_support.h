#ifndef BHARAT_SDK_INTERNAL_NATIVE_SUPPORT_H
#define BHARAT_SDK_INTERNAL_NATIVE_SUPPORT_H

#include <stddef.h>
#include <stdint.h>

/* Private implementation boundary for the NATIVE SDK backend. These helpers are
 * built only from Bharat-OS UAPI/runtime headers and are never installed. */
int64_t bh_native_syscall(long sysno, long arg1, long arg2, long arg3,
                          long arg4, long arg5, long arg6);
int bh_native_sdk_console_write(const char *message, size_t length);
int bh_native_sdk_query_system(uint32_t *cpu_count);
int bh_native_sdk_time_now(uint64_t *nanoseconds);
int bh_native_sdk_sleep_ticks(uint64_t ticks);
void bh_native_sdk_process_exit(int32_t status);

#endif
