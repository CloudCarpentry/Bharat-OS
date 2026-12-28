#ifndef LINUX_HELLO_FILES_H
#define LINUX_HELLO_FILES_H

/* What does not work with threads that wait for pipes, events and timers, or NULL */
const char *files_failed_step(void);

/* Starts threads that wait for them until the program ends. Returns 0 if it could not. */
int files_wait_forever(void);

#endif
