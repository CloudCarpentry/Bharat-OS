#include <bharat/uapi/syscall/bh_syscall.h>

#include "native_support.h"

/* Keep the authoritative syscall declaration and UAPI status values in a
 * separate translation unit from the public SDK headers, whose SDK status
 * values intentionally differ. */
int64_t bh_native_syscall(long sysno, long arg1, long arg2, long arg3,
                          long arg4, long arg5, long arg6) {
    return bharat_syscall(sysno, arg1, arg2, arg3, arg4, arg5, arg6);
}
