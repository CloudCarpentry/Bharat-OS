#ifndef LINUX_HELLO_PAGES_H
#define LINUX_HELLO_PAGES_H

/* Pages whose rights or contents change while threads on other CPUs write to them. Returns NULL,
 * or the name of the first step that did not work. */
const char *pages_failed_step(void);

#endif /* LINUX_HELLO_PAGES_H */
