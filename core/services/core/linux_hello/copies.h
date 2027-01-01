#ifndef LINUX_HELLO_COPIES_H
#define LINUX_HELLO_COPIES_H

/* What a copy gets, as the program and its launcher chose. Returns NULL, or the name of the first
 * step that did not work. */
const char *copies_failed_step(void);

/* The exit status, or -1 if the program was not started by these checks */
int copies_started_as(int argc, char **argv);

#endif /* LINUX_HELLO_COPIES_H */
