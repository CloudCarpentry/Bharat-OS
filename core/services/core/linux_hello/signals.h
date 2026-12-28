#ifndef LINUX_HELLO_SIGNALS_H
#define LINUX_HELLO_SIGNALS_H

/* NULL, or what of signals went wrong */
const char *signals_failed_step(void);

/* Before execve(), and in the program that it started: what of signals stays and what does not */
void signals_prepare_exec(void);
int signals_are_kept_by_exec(void);

#endif
