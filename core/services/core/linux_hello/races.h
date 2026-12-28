#ifndef LINUX_HELLO_RACES_H
#define LINUX_HELLO_RACES_H

/* Signals for threads that move, wait, block signals and end meanwhile. NULL, or what went
 * wrong: a signal that got lost, came twice or reached a thread that it was not for. */
const char *races_failed_step(void);

#endif
