#ifndef LINUX_HELLO_FRAMES_H
#define LINUX_HELLO_FRAMES_H

/* What a program may write to the frame of a handler, or give to rt_sigreturn(). It either goes
 * on without any more rights than before, or it ends. NULL, or what went wrong. */
const char *frames_failed_step(void);

#endif
