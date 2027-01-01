/*
 * Shared Linux syscall and microkernel-equivalent benchmark.
 * Runs the exact same static binary on BOTH:
 *   1. Bharat-OS Linux personality (x86_64, arm64, arm32, riscv64)
 *   2. Actual Linux on QEMU (x86_64, arm64, arm32, riscv64)
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <linux/perf_event.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define BATCHES 21
#define SINGLES 1000
#define BATCH_OF_SLOW_ONES 100

static double now_us(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t) != 0) return 0.0;
    return (double)t.tv_sec * 1e6 + (double)t.tv_nsec / 1e3;
}

static int compare_double(const void *a, const void *b) {
    const double x = *(const double *)a;
    const double y = *(const double *)b;
    return (x > y) - (x < y);
}

/* What this program and the children that it waited for cost the kernel. Bharat-OS tells it in
 * a file of its own. Linux does with getrusage() and a counter, but says nothing about the
 * flushes. */
enum { FAULTS, WAITS, PREEMPTS, MOVES, FLUSHES, MEMORY_KIB, COSTS };
#define UNKNOWN (-1L)

static int g_moves_counter = -1;

static void count_moves(void) {
    struct perf_event_attr attr;
    memset(&attr, 0, sizeof(attr));
    attr.type = PERF_TYPE_SOFTWARE;
    attr.size = sizeof(attr);
    attr.config = PERF_COUNT_SW_CPU_MIGRATIONS;
    attr.inherit = 1;
    g_moves_counter = (int)syscall(SYS_perf_event_open, &attr, 0, -1, -1, 0UL);
}

static void read_costs(long cost[COSTS]) {
    static const char *const names[COSTS] = {"faults ", "waits ", "preempts ", "moves ",
                                             "flushes ", "most_memory_kib "};
    char text[512];
    const int file = open("/proc/bharat/usage", O_RDONLY);
    if (file >= 0) {
        const ssize_t length = read(file, text, sizeof(text) - 1);
        close(file);
        text[length > 0 ? length : 0] = 0;
        for (int i = 0; i < COSTS; ++i) {
            const char *at = strstr(text, names[i]);
            cost[i] = at ? atol(at + strlen(names[i])) : UNKNOWN;
        }
        return;
    }
    struct rusage own, children;
    for (int i = 0; i < COSTS; ++i) cost[i] = UNKNOWN;
    if (getrusage(RUSAGE_SELF, &own) != 0 || getrusage(RUSAGE_CHILDREN, &children) != 0) return;
    cost[FAULTS] = own.ru_minflt + own.ru_majflt + children.ru_minflt + children.ru_majflt;
    cost[WAITS] = own.ru_nvcsw + children.ru_nvcsw;
    cost[PREEMPTS] = own.ru_nivcsw + children.ru_nivcsw;
    cost[MEMORY_KIB] = own.ru_maxrss > children.ru_maxrss ? own.ru_maxrss : children.ru_maxrss;
    long long moves = 0;
    if (g_moves_counter >= 0 && read(g_moves_counter, &moves, sizeof(moves)) == sizeof(moves))
        cost[MOVES] = (long)moves;
}

static void report_costs(const char *name, int operations, const long before[COSTS]) {
    long after[COSTS];
    read_costs(after);
    printf("LINUX_BENCH_COST: %s %d", name, operations);
    for (int i = 0; i < MEMORY_KIB; ++i)
        printf(" %ld", after[i] == UNKNOWN ? UNKNOWN : after[i] - before[i]);
    puts("");
}

/* The part in percent of the sorted samples that are not larger */
static double percentile(const double *sorted, int count, int percent) {
    return sorted[(count * percent + 99) / 100 - 1];
}

/* A batch hides the operation that took long, so these are timed one by one. Each time has one
 * reading of the clock in it. */
static void report_tail(const char *name, double *single, int count) {
    qsort(single, (size_t)count, sizeof(*single), compare_double);
    printf("LINUX_BENCH_TAIL: %s %d %.2f %.2f %.2f\n", name, count, percentile(single, count, 50),
           percentile(single, count, 95), percentile(single, count, 99));
}

/* Operations that take long come in small batches, and are timed one by one there */
static void measure(const char *name, int rounds, void (*operation)(void)) {
    static double single[BATCHES * BATCH_OF_SLOW_ONES];
    const int slow = rounds < BATCH_OF_SLOW_ONES;
    int singles = 0;
    double batch[BATCHES];
    long before[COSTS];
    read_costs(before);
    for (int b = 0; b < BATCHES; ++b) {
        const double start = now_us();
        double last = start;
        for (int i = 0; i < rounds; ++i) {
            operation();
            if (!slow) continue;
            const double now = now_us();
            single[singles++] = now - last;
            last = now;
        }
        batch[b] = (now_us() - start) / (double)rounds;
    }
    report_costs(name, BATCHES * rounds, before);
    while (!slow && singles < SINGLES) {
        const double start = now_us();
        operation();
        single[singles++] = now_us() - start;
    }
    report_tail(name, single, singles);
    qsort(batch, BATCHES, sizeof(*batch), compare_double);
    printf("LINUX_BENCH: %s %.2f\n", name, batch[BATCHES / 2]);
}

static void op_syscall_getpid(void) { (void)syscall(SYS_getpid); }

static void op_clock_gettime(void) {
    struct timespec t;
    (void)clock_gettime(CLOCK_MONOTONIC, &t);
}

static void op_yield(void) { (void)sched_yield(); }

static void op_mmap_touch_munmap(void) {
    volatile char *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
                           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) {
        puts("LINUX_BENCH: FAILED mmap");
        return;
    }
    p[0] = 1;
    (void)munmap((void *)p, 4096);
}

static void op_mmap_touch_munmap_64k(void) {
    const size_t size = 16 * 4096;
    volatile char *p = mmap(NULL, size, PROT_READ | PROT_WRITE,
                           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) {
        puts("LINUX_BENCH: FAILED mmap_64k");
        return;
    }
    for (size_t off = 0; off < size; off += 4096) p[off] = 1;
    (void)munmap((void *)p, size);
}

static void op_pipe_create_close(void) {
    int fds[2];
    if (pipe(fds) != 0) {
        puts("LINUX_BENCH: FAILED pipe_create_close");
        return;
    }
    close(fds[0]);
    close(fds[1]);
}

static int g_ready_pipe[2];

static void op_poll_ready_fd(void) {
    struct pollfd pfd = {.fd = g_ready_pipe[0], .events = POLLIN};
    if (poll(&pfd, 1, 0) != 1 || !(pfd.revents & POLLIN)) {
        puts("LINUX_BENCH: FAILED poll_ready_fd");
    }
}

static int write_all(int fd, const void *buf, size_t len) {
    const char *p = (const char *)buf;
    while (len > 0) {
        const ssize_t n = write(fd, p, len);
        if (n <= 0) return -1;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

static int read_all(int fd, void *buf, size_t len) {
    char *p = (char *)buf;
    while (len > 0) {
        const ssize_t n = read(fd, p, len);
        if (n <= 0) return -1;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

#define PIPE_4K_SIZE 4096
static int g_request[2], g_reply[2];
static char g_pipe_4k_tx[PIPE_4K_SIZE];
static char g_pipe_4k_rx[PIPE_4K_SIZE];

static void *pipe_4k_service(void *arg) {
    static char buf[PIPE_4K_SIZE];
    (void)arg;
    while (read_all(g_request[0], buf, sizeof(buf)) == 0 && buf[0] != 0 &&
           write_all(g_reply[1], buf, sizeof(buf)) == 0) {}
    return NULL;
}

static void op_pipe_transfer_4k(void) {
    g_pipe_4k_tx[0] = 1;
    if (write_all(g_request[1], g_pipe_4k_tx, sizeof(g_pipe_4k_tx)) != 0 ||
        read_all(g_reply[0], g_pipe_4k_rx, sizeof(g_pipe_4k_rx)) != 0) {
        puts("LINUX_BENCH: FAILED pipe_transfer_4k");
    }
}

static pthread_mutex_t g_cv_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv_ask = PTHREAD_COND_INITIALIZER;
static pthread_cond_t g_cv_ans = PTHREAD_COND_INITIALIZER;
static int g_cv_turn;
static int g_cv_stop;

static void *condvar_service(void *arg) {
    (void)arg;
    pthread_mutex_lock(&g_cv_lock);
    for (;;) {
        while (!g_cv_turn && !g_cv_stop) pthread_cond_wait(&g_cv_ask, &g_cv_lock);
        if (g_cv_stop) break;
        g_cv_turn = 0;
        pthread_cond_signal(&g_cv_ans);
    }
    pthread_mutex_unlock(&g_cv_lock);
    return NULL;
}

static void op_condvar_round_trip(void) {
    pthread_mutex_lock(&g_cv_lock);
    g_cv_turn = 1;
    pthread_cond_signal(&g_cv_ask);
    while (g_cv_turn) pthread_cond_wait(&g_cv_ans, &g_cv_lock);
    pthread_mutex_unlock(&g_cv_lock);
}

#define PARALLEL_IPC_PAIRS 2
#define PARALLEL_IPC_TRIPS 50

struct ipc_pair {
    int req[2];
    int rep[2];
};

static void *parallel_ipc_responder(void *arg) {
    struct ipc_pair *pair = (struct ipc_pair *)arg;
    char b;
    for (int i = 0; i < PARALLEL_IPC_TRIPS; ++i) {
        if (read(pair->req[0], &b, 1) != 1 || write(pair->rep[1], &b, 1) != 1) return NULL;
    }
    return NULL;
}

static void *parallel_ipc_requester(void *arg) {
    struct ipc_pair *pair = (struct ipc_pair *)arg;
    char b = 1;
    for (int i = 0; i < PARALLEL_IPC_TRIPS; ++i) {
        if (write(pair->req[1], &b, 1) != 1 || read(pair->rep[0], &b, 1) != 1) return NULL;
    }
    return NULL;
}

static void op_parallel_ipc_4cpus(void) {
    struct ipc_pair pairs[PARALLEL_IPC_PAIRS];
    pthread_t req_t[PARALLEL_IPC_PAIRS], rep_t[PARALLEL_IPC_PAIRS];
    for (int i = 0; i < PARALLEL_IPC_PAIRS; ++i) {
        if (pipe(pairs[i].req) != 0 || pipe(pairs[i].rep) != 0) {
            puts("LINUX_BENCH: FAILED parallel_ipc_pipe");
            return;
        }
    }
    for (int i = 0; i < PARALLEL_IPC_PAIRS; ++i) {
        if (pthread_create(&rep_t[i], NULL, parallel_ipc_responder, &pairs[i]) != 0 ||
            pthread_create(&req_t[i], NULL, parallel_ipc_requester, &pairs[i]) != 0) {
            puts("LINUX_BENCH: FAILED parallel_ipc_thread");
            return;
        }
    }
    for (int i = 0; i < PARALLEL_IPC_PAIRS; ++i) {
        pthread_join(req_t[i], NULL);
        pthread_join(rep_t[i], NULL);
        close(pairs[i].req[0]);
        close(pairs[i].req[1]);
        close(pairs[i].rep[0]);
        close(pairs[i].rep[1]);
    }
}

static void *nothing(void *arg) {
    (void)arg;
    return NULL;
}

static void op_thread_start_and_join(void) {
    pthread_t thread;
    if (pthread_create(&thread, NULL, nothing, NULL) != 0 ||
        pthread_join(thread, NULL) != 0) {
        puts("LINUX_BENCH: FAILED thread");
    }
}

static void *pipe_service(void *arg) {
    char byte;
    (void)arg;
    while (read(g_request[0], &byte, 1) == 1 && byte != 0 &&
           write(g_reply[1], &byte, 1) == 1) {}
    return NULL;
}

static void op_pipe_round_trip(void) {
    char byte = 1;
    if (write(g_request[1], &byte, 1) != 1 || read(g_reply[0], &byte, 1) != 1) {
        puts("LINUX_BENCH: FAILED pipe");
    }
}

static sem_t g_ask, g_answer;
static volatile int g_stop;

static void *futex_service(void *arg) {
    (void)arg;
    for (;;) {
        sem_wait(&g_ask);
        if (g_stop) return NULL;
        sem_post(&g_answer);
    }
}

static void op_futex_round_trip(void) {
    sem_post(&g_ask);
    sem_wait(&g_answer);
}

/* A program that waits must not take time from one that works */
#define WAITING 3
static int g_quiet[2];

static void *wait_for_pipe(void *arg) {
    char byte;
    (void)arg;
    (void)!read(g_quiet[0], &byte, 1);
    return NULL;
}

static void *wait_for_poll(void *arg) {
    struct pollfd file = {.fd = g_quiet[0], .events = POLLIN};
    (void)arg;
    (void)poll(&file, 1, -1);
    return NULL;
}

static void measure_beside(const char *name, void *(*wait)(void *)) {
    pthread_t waiting[WAITING];
    if (pipe(g_quiet) != 0) {
        puts("LINUX_BENCH: FAILED quiet_pipe");
        return;
    }
    for (int i = 0; i < WAITING; ++i)
        if (pthread_create(&waiting[i], NULL, wait, NULL) != 0) puts("LINUX_BENCH: FAILED waiting");
    measure(name, 200, op_mmap_touch_munmap);
    close(g_quiet[1]);
    for (int i = 0; i < WAITING; ++i) pthread_join(waiting[i], NULL);
    close(g_quiet[0]);
}

/* Threads that mostly compute and now and then ask the kernel for something small. That must
 * not pull them all onto one CPU. */
#define MIX_THREADS 4
#define MIX_PARTS 200
#define MIX_TURNS 20000

static void *compute_and_call(void *arg) {
    for (int part = 0; part < MIX_PARTS; ++part) {
        for (volatile int turn = 0; turn < MIX_TURNS; ++turn) {}
        (void)syscall(SYS_gettid);
    }
    return arg;
}

static void op_compute_and_call_together(void) {
    pthread_t threads[MIX_THREADS];
    for (int i = 0; i < MIX_THREADS; ++i)
        if (pthread_create(&threads[i], NULL, compute_and_call, NULL) != 0) {
            puts("LINUX_BENCH: FAILED mix");
            return;
        }
    for (int i = 0; i < MIX_THREADS; ++i) pthread_join(threads[i], NULL);
}

static volatile sig_atomic_t g_handled;

static void count_signal(int signal) {
    (void)signal;
    ++g_handled;
}

/* Kernel, handler, kernel, and back to where the signal arrived */
static void op_signal_to_itself(void) {
    const int before = g_handled;
    if (kill(getpid(), SIGUSR1) != 0 || g_handled != before + 1) puts("LINUX_BENCH: FAILED signal");
}

static void measure_signal_to_itself(void) {
    struct sigaction action = {.sa_handler = count_signal};
    if (sigaction(SIGUSR1, &action, NULL) != 0) {
        puts("LINUX_BENCH: FAILED sigaction");
        return;
    }
    measure("signal_to_itself", 300, op_signal_to_itself);
    (void)signal(SIGUSR1, SIG_DFL);
}

static pid_t g_partner;
static sigset_t g_awaited;

static void op_signal_round_trip(void) {
    if (kill(g_partner, SIGUSR1) != 0 || sigwaitinfo(&g_awaited, NULL) != SIGUSR2)
        puts("LINUX_BENCH: FAILED signal_answer");
}

/* Two programs that wait for each other's signals. At the end SIGTERM ends the child. */
static void measure_signals_between_programs(void) {
    const pid_t parent = getpid();
    sigset_t both;
    int status = 0;
    sigemptyset(&both);
    sigaddset(&both, SIGUSR1);
    sigaddset(&both, SIGUSR2);
    sigemptyset(&g_awaited);
    sigaddset(&g_awaited, SIGUSR2);
    sigprocmask(SIG_BLOCK, &both, NULL);
    g_partner = fork();
    if (g_partner == 0) {
        sigdelset(&both, SIGUSR2);
        while (sigwaitinfo(&both, NULL) == SIGUSR1 && kill(parent, SIGUSR2) == 0) {}
        _exit(1);
    }
    if (g_partner > 0) measure("signal_round_trip.programs", 300, op_signal_round_trip);
    if (g_partner < 0 || kill(g_partner, SIGTERM) != 0 ||
        waitpid(g_partner, &status, 0) != g_partner || !WIFSIGNALED(status))
        puts("LINUX_BENCH: FAILED signal_programs");
}

/* A program that copies itself, with this much memory of its own. The child writes to all of
 * it, to a quarter or to none, because a kernel may leave the copying to the writes. */
#define PAGE 4096
#define MIB (1024 * 1024)
static char *g_memory;
static int g_memory_bytes;
static int g_child_writes; /* to every page if 1, to every fourth if 4, to none if 0 */

static void op_fork_exit_wait(void) {
    const pid_t child = fork();
    if (child == 0) {
        for (int i = 0; g_child_writes && i < g_memory_bytes;
             i += PAGE * g_child_writes)
            ((volatile char *)g_memory)[i] = 2;
        _exit(0);
    }
    int status = 1;
    if (child < 0 || waitpid(child, &status, 0) != child || status != 0)
        puts("LINUX_BENCH: FAILED fork");
}

static void measure_fork(const char *name, int mib, int child_writes) {
    g_memory_bytes = mib * MIB;
    g_child_writes = child_writes;
    if (mib != 0) {
        g_memory = mmap(NULL, (size_t)g_memory_bytes, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (g_memory == MAP_FAILED) {
            puts("LINUX_BENCH: FAILED fork_memory");
            return;
        }
        for (int i = 0; i < g_memory_bytes; i += PAGE) g_memory[i] = 1;
    }
    measure(name, 5, op_fork_exit_wait);
    if (mib != 0) munmap(g_memory, (size_t)g_memory_bytes);
}

/* The same with a child that does not get the memory */
static void measure_fork_without_memory(void) {
    const size_t bytes = 16U * MIB;
    char *memory = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (memory == MAP_FAILED || madvise(memory, bytes, MADV_DONTFORK) != 0) {
        puts("LINUX_BENCH: FAILED fork_without_memory");
        return;
    }
    for (size_t i = 0; i < bytes; i += PAGE) memory[i] = 1;
    g_child_writes = 0;
    measure("fork_exit_wait.own_16mib_left_out", 5, op_fork_exit_wait);
    munmap(memory, bytes);
}

/* Bharat-OS can also copy all memory in fork() itself. Linux has nothing to compare it with. */
static void measure_fork_at_once(void) {
    const int file = open("/proc/bharat/copy", O_WRONLY);
    if (file < 0) return;
    if (write(file, "at-once", 7) == 7) {
        measure_fork("fork_exit_wait.own_16mib_at_once", 16, 0);
        measure_fork("fork_exit_wait.own_16mib_written_at_once", 16, 1);
        if (write(file, "auto", 4) != 4) puts("LINUX_BENCH: FAILED copy_strategy");
    } else {
        puts("LINUX_BENCH: FAILED copy_strategy");
    }
    close(file);
}

static char *g_own_path;

/* What a shell does for each command. The new program is this one, and ends at once. */
static void op_fork_exec_exit_wait(void) {
    const pid_t child = fork();
    if (child == 0) {
        char *argv[] = {g_own_path, "--exit", NULL};
        (void)execv(g_own_path, argv);
        _exit(1);
    }
    int status = 1;
    if (child < 0 || waitpid(child, &status, 0) != child || status != 0)
        puts("LINUX_BENCH: FAILED exec");
}

static void measure_pipe_between_programs(void) {
    if (pipe(g_request) != 0 || pipe(g_reply) != 0) {
        puts("LINUX_BENCH: FAILED program_pipes");
        return;
    }
    const pid_t child = fork();
    if (child == 0) {
        (void)pipe_service(NULL);
        _exit(0);
    }
    const char end = 0;
    int status = 1;
    if (child > 0) measure("pipe_round_trip.programs", 300, op_pipe_round_trip);
    if (child < 0 || write(g_request[1], &end, 1) != 1 || waitpid(child, &status, 0) != child ||
        status != 0) puts("LINUX_BENCH: FAILED program_pipe");
    for (int i = 0; i < 2; ++i) {
        close(g_request[i]);
        close(g_reply[i]);
    }
}

static void report_boot_evidence(void) {
    struct utsname info;
    const char *release = "unknown";
    const char *machine = "unknown";
    if (uname(&info) == 0) {
        release = info.release;
        machine = info.machine;
    }
    long cpus_online = sysconf(_SC_NPROCESSORS_ONLN);
    if (cpus_online < 0) cpus_online = 0;
    printf("LINUX_BENCH_BOOT: start\n");
    printf("LINUX_BENCH_SYS: kernel=%s machine=%s cpus_online=%ld batches=%d "
           "singles=%d slow_batch_ops=%d\n",
           release, machine, cpus_online, BATCHES, SINGLES, BATCH_OF_SLOW_ONES);
    fflush(stdout);
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "--exit") == 0) return 0;
    /* The launcher offers the program under this path. Linux started it from a file. */
    g_own_path = argv[0][0] == '/' ? argv[0] : "/bin/linux_hello";
    setvbuf(stdout, NULL, _IOLBF, 0);
    report_boot_evidence();
    count_moves();

    measure("syscall.getpid", 2000, op_syscall_getpid);
    measure("syscall.clock_gettime", 2000, op_clock_gettime);
    measure("yield", 2000, op_yield);
    measure("pipe_create_close", 500, op_pipe_create_close);
    if (pipe(g_ready_pipe) == 0) {
        const char ready = 1;
        if (write(g_ready_pipe[1], &ready, 1) == 1) {
            measure("poll_ready_fd", 500, op_poll_ready_fd);
        }
        close(g_ready_pipe[0]);
        close(g_ready_pipe[1]);
    }
    measure("mmap_touch_munmap", 200, op_mmap_touch_munmap);
    measure("mmap_touch_munmap_64k", 100, op_mmap_touch_munmap_64k);
    measure("thread_start_and_join", 100, op_thread_start_and_join);

    if (pipe(g_request) == 0 && pipe(g_reply) == 0) {
        pthread_t service;
        const char end = 0;
        if (pthread_create(&service, NULL, pipe_service, NULL) == 0) {
            measure("pipe_round_trip", 300, op_pipe_round_trip);
            if (write(g_request[1], &end, 1) != 1) puts("LINUX_BENCH: FAILED pipe_end");
            pthread_join(service, NULL);
        } else {
            puts("LINUX_BENCH: FAILED pipe_thread");
        }
        close(g_request[0]);
        close(g_request[1]);
        close(g_reply[0]);
        close(g_reply[1]);
    } else {
        puts("LINUX_BENCH: SKIPPED pipe_round_trip");
    }

    if (pipe(g_request) == 0 && pipe(g_reply) == 0) {
        pthread_t service;
        memset(g_pipe_4k_tx, 0x5a, sizeof(g_pipe_4k_tx));
        if (pthread_create(&service, NULL, pipe_4k_service, NULL) == 0) {
            measure("pipe_transfer_4k", 150, op_pipe_transfer_4k);
            g_pipe_4k_tx[0] = 0;
            (void)write_all(g_request[1], g_pipe_4k_tx, sizeof(g_pipe_4k_tx));
            pthread_join(service, NULL);
        } else {
            puts("LINUX_BENCH: FAILED pipe_4k_thread");
        }
        close(g_request[0]);
        close(g_request[1]);
        close(g_reply[0]);
        close(g_reply[1]);
    }

    measure_beside("mmap_beside_3_reading_threads", wait_for_pipe);
    measure_beside("mmap_beside_3_polling_threads", wait_for_poll);

    if (sem_init(&g_ask, 0, 0) == 0 && sem_init(&g_answer, 0, 0) == 0) {
        pthread_t service;
        g_stop = 0;
        if (pthread_create(&service, NULL, futex_service, NULL) == 0) {
            measure("futex_round_trip", 300, op_futex_round_trip);
            g_stop = 1;
            sem_post(&g_ask);
            pthread_join(service, NULL);
        } else {
            puts("LINUX_BENCH: FAILED futex_thread");
        }
        sem_destroy(&g_ask);
        sem_destroy(&g_answer);
    } else {
        puts("LINUX_BENCH: SKIPPED futex_round_trip");
    }

    {
        pthread_t service;
        g_cv_turn = 0;
        g_cv_stop = 0;
        if (pthread_create(&service, NULL, condvar_service, NULL) == 0) {
            measure("condvar_round_trip", 300, op_condvar_round_trip);
            pthread_mutex_lock(&g_cv_lock);
            g_cv_stop = 1;
            pthread_cond_signal(&g_cv_ask);
            pthread_mutex_unlock(&g_cv_lock);
            pthread_join(service, NULL);
        } else {
            puts("LINUX_BENCH: FAILED condvar_thread");
        }
    }

    measure("parallel_ipc.threads_4", 5, op_parallel_ipc_4cpus);
    measure("compute_and_call.threads_4", 1, op_compute_and_call_together);
    measure_signal_to_itself();

    measure_fork("fork_exit_wait.own_0", 0, 0);
    measure_fork("fork_exit_wait.own_1mib", 1, 0);
    measure_fork("fork_exit_wait.own_1mib_written", 1, 1);
    measure_fork("fork_exit_wait.own_16mib", 16, 0);
    measure_fork("fork_exit_wait.own_16mib_quarter_written", 16, 4);
    measure_fork("fork_exit_wait.own_16mib_written", 16, 1);
    measure_fork_without_memory();
    measure_fork_at_once();
    measure("fork_exec_exit_wait", 5, op_fork_exec_exit_wait);
    measure_pipe_between_programs();
    measure_signals_between_programs();

    long cost[COSTS];
    read_costs(cost);
    printf("LINUX_BENCH_MEMORY: %ld\n", cost[MEMORY_KIB]);
    puts("LINUX_BENCH: DONE");
    if (getpid() == 1) {
        for (;;) pause(); /* Running as Linux PID 1 init */
    }
    return 42; /* LINUX_HELLO_SUCCESS on Bharat-OS */
}
