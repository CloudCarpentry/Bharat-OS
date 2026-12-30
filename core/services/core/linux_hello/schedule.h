#ifndef LINUX_HELLO_SCHEDULE_H
#define LINUX_HELLO_SCHEDULE_H

/* What does not work with priorities of threads, or NULL. must_be_allowed: the program may use
 * real-time priorities, and it is a mistake if it cannot. */
const char *schedule_failed_step(int must_be_allowed);

#endif
