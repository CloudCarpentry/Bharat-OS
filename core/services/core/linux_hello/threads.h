#ifndef LINUX_HELLO_THREADS_H
#define LINUX_HELLO_THREADS_H

/* What does not work with threads, or NULL */
const char *threads_failed_step(void);

/* Starts a thread that waits forever and one that runs last(), and ends the first thread. The
 * program has to go on without it. Returns only if a thread could not be started. */
int threads_end_from_another(void *(*last)(void *));

#endif
