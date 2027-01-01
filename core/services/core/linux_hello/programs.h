#ifndef LINUX_HELLO_PROGRAMS_H
#define LINUX_HELLO_PROGRAMS_H

/* What does not work with programs that fork() starts, or NULL */
const char *programs_failed_step(void);

/* Leaves a child that would run longer than this program. Returns 0 if it could not. */
int programs_leave_child(void);

#endif
