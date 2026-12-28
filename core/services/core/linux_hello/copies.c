#include "copies.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#define PAGE 4096U
#define PAGES 5U
#define SELF "/bin/linux_hello"
#define MODE "--is-copied"
#define STATUS 29
#define COPY_FILE "/proc/bharat/copy"
#define WORD 16U

/* --- The way the whole program is copied. Linux has no such file. --- */

static int says(const char *word) {
    char text[WORD] = {0};
    const int file = open(COPY_FILE, O_RDONLY);
    const ssize_t length = file < 0 ? -1 : read(file, text, sizeof(text) - 1U);
    if (file >= 0) (void)close(file);
    return length == (ssize_t)strlen(word) + 1 && strncmp(text, word, strlen(word)) == 0 &&
           text[length - 1] == '\n';
}

/* 0 or the error */
static int choose(const char *word) {
    const int file = open(COPY_FILE, O_WRONLY);
    if (file < 0) return -1;
    errno = 0;
    const int error = write(file, word, strlen(word)) == (ssize_t)strlen(word) ? 0 : errno;
    (void)close(file);
    return error;
}

static int status_of(pid_t child) {
    int status = -1;
    return child > 0 && waitpid(child, &status, 0) == child ? status : -1;
}

static int is_kept(const char *word) {
    char mode[] = MODE;
    char self[] = SELF;
    char argument[WORD];
    char *argv[] = {self, mode, strcpy(argument, word), NULL};
    char *environment[] = {NULL};
    const pid_t child = fork();
    if (child == 0) {
        if (says(word)) (void)execve(SELF, argv, environment);
        _exit(1);
    }
    return status_of(child) == STATUS << 8 && says(word);
}

int copies_started_as(int argc, char **argv) {
    if (argc != 3 || strcmp(argv[1], MODE) != 0) return -1;
    return says(argv[2]) ? STATUS : 1;
}

/* What the child chooses is not for its parent */
static int is_own_choice(void) {
    const pid_t child = fork();
    if (child == 0) _exit(choose("at-once") == 0 && says("at-once") ? 0 : 1);
    return status_of(child) == 0 && says("auto");
}

/* --- Single areas --- */

static volatile unsigned char *g_memory;

static void fill(void) {
    for (unsigned page = 0; page < PAGES; ++page) g_memory[page * PAGE] = (unsigned char)(page + 1U);
}
static int advise(unsigned page, unsigned count, int advice) {
    return madvise((void *)&g_memory[page * PAGE], count * PAGE, advice);
}
static unsigned char at(unsigned page) { return g_memory[page * PAGE]; }

/* 0: the page is not there, 1: it is */
static int is_there(unsigned page) {
    const pid_t child = fork();
    if (child == 0) {
        (void)signal(SIGSEGV, SIG_DFL);
        _exit(at(page) == 0xFFU ? 1 : 0);
    }
    const int status = status_of(child);
    return status == 0 ? 1 : status == SIGSEGV ? 0 : -1;
}

/* Page 1 is left out, and page 3 is empty in every copy */
static int child_has_the_rest(void) {
    if (at(0) != 1U || at(2) != 3U || at(4) != 5U || at(3) != 0U || is_there(1) != 0) return 0;
    g_memory[3U * PAGE] = 9U;
    const pid_t grandchild = fork();
    if (grandchild == 0) _exit(at(3) == 0U && at(0) == 1U ? 0 : 1);
    /* The address is free */
    void *own = mmap((void *)&g_memory[PAGE], PAGE, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    return status_of(grandchild) == 0 && own != MAP_FAILED && at(1) == 0U && at(3) == 9U;
}

static int areas_are_left_out(void) {
    fill();
    if (advise(1, 1, MADV_DONTFORK) != 0 || advise(3, 1, MADV_WIPEONFORK) != 0) return 0;
    pid_t child = fork();
    if (child == 0) _exit(child_has_the_rest() ? 0 : 1);
    if (status_of(child) != 0 || at(1) != 2U || at(3) != 4U) return 0;

    if (advise(1, 1, MADV_DOFORK) != 0 || advise(3, 1, MADV_KEEPONFORK) != 0) return 0;
    child = fork();
    if (child == 0) _exit(at(1) == 2U && at(3) == 4U ? 0 : 1);
    return status_of(child) == 0;
}

static int bad_advice_fails(void) {
    void *start = (void *)g_memory;
    errno = 0;
    if (madvise((char *)start + 1, PAGE, MADV_DONTFORK) != -1 || errno != EINVAL) return 0;
    errno = 0;
    if (madvise(start, PAGE, 12345) != -1 || errno != EINVAL) return 0;
    if (madvise(start, 0, MADV_DONTFORK) != 0) return 0;
    /* A hole does not keep the rest from being done */
    if (munmap((void *)&g_memory[2U * PAGE], PAGE) != 0) return 0;
    errno = 0;
    if (advise(1, 3, MADV_DONTFORK) != -1 || errno != ENOMEM) return 0;
    return is_there(0) == 1 && is_there(1) == 0 && is_there(3) == 0 && is_there(4) == 1;
}

static const char *areas_failed_step(void) {
    void *memory = mmap(NULL, PAGES * PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (memory == MAP_FAILED) return "memory for copies";
    g_memory = memory;
    const char *failed = NULL;
    if (!areas_are_left_out()) failed = "areas that fork() leaves out";
    if (!failed && !bad_advice_fails()) failed = "madvise() that is refused";
    return munmap(memory, PAGES * PAGE) == 0 || failed ? failed : "the end of copies";
}

const char *copies_failed_step(void) {
    static const char *const words[] = {"shared", "at-once", "auto"};
    const char *failed = areas_failed_step();
    if (failed || access("/proc/bharat/usage", R_OK) != 0) return failed;

    if (says("at-once")) { /* so init wants it */
        for (unsigned i = 0; i < 3U; ++i)
            if (choose(words[i]) != EPERM) return "a way to copy that is not allowed";
        return is_kept("at-once") ? NULL : "the way that the launcher chose";
    }
    if (!says("auto") || choose("other") != EINVAL || !says("auto")) return "the usual way to copy";
    for (unsigned i = 0; i < 3U; ++i) {
        const int error = choose(words[i]);
        if (i == 0U && error == EPERM) continue; /* a kernel that cannot share */
        if (error != 0 || !is_kept(words[i])) return "a way to copy that was chosen";
        failed = areas_failed_step();
        if (failed) return failed;
    }
    return is_own_choice() ? NULL : "a child that chooses for itself";
}
