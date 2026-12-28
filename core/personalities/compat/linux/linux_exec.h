#ifndef BHARAT_LINUX_EXEC_H
#define BHARAT_LINUX_EXEC_H

#include <stdint.h>

#include "linux_compat.h"
#include "trap/syscall_context.h"

/*
 * There are no files, so a program can start only what its launcher offered to it: images under
 * absolute paths, each behind a capability in the CSpace of the program. A program made by
 * fork() gets its own capabilities to the same images, and none of them passes them on.
 */
typedef struct linux_offers linux_offers_t;

/* personality_ops_t.offer_executable */
kstatus_t linux_offer_executable(struct bh_process *process, const char *path, uint32_t cap);
/* For a copy that does not run yet. What the launcher has taken back is left out. */
kstatus_t linux_copy_offers(const struct bh_process *from, linux_process_state_t *to_state,
                            struct bh_process *to);

bh_operation_result_t linux_sys_execve(bh_syscall_ctx_t *ctx);

/* path as seen from the directory cwd, without ".", ".." and double "/". False if it does not
 * fit. */
bool linux_absolute_path(const char *cwd, const char *path, char *out, size_t size);

#endif
