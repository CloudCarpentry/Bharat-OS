#ifndef LINUX_HELLO_EXEC_H
#define LINUX_HELLO_EXEC_H

/* NULL, or what of execve() went wrong. init offers this very program under two paths. */
const char *exec_failed_step(void);

/* What this program does when the checks started it with execve(): argv[1] says it. Returns its
 * exit status, or -1 if it was started in another way. */
int exec_started_as(int argc, char **argv);

/* This program once more, which ends at once with that status. Returns if it fails. */
#define EXEC_STATUS 9
void exec_only_to_end(void);

#endif
