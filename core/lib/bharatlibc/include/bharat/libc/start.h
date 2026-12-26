#ifndef BHARATLIBC_START_H
#define BHARATLIBC_START_H

#include <stdint.h>

/* What the start code of a program calls, see core/lib/runtime/src/crt0.c. A program with
 * its own _start that uses malloc() or threads calls bh_libc_start() first.
 *
 * process_cap: bootstrap.self_process_cap of the startup information */
void bh_libc_start(uint32_t process_cap);
/* After main(): runs the functions of atexit() */
void bh_libc_finish(void);

#endif
