/* Runs as the first program of a Linux kernel and measures what smp_bench_user.c measures on
 * Bharat-OS. See tools/bench/run_linux_compare.py. */
#define _GNU_SOURCE
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <compute_check.h>

#define BATCHES 21

static double now_us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e6 + (double)t.tv_nsec / 1e3;
}

static int compare(const void *a, const void *b) {
    const double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static void run_on(int cpu) {
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(cpu, &set);
    if (sched_setaffinity(0, sizeof(set), &set) != 0) puts("LINUX_BENCH: FAILED affinity");
}

static void measure(const char *name, int rounds, void (*operation)(void)) {
    double batch[BATCHES];
    for (int b = 0; b < BATCHES; ++b) {
        const double start = now_us();
        for (int i = 0; i < rounds; ++i) operation();
        batch[b] = (now_us() - start) / rounds;
    }
    qsort(batch, BATCHES, sizeof(*batch), compare);
    printf("LINUX_BENCH: %s %.2f\n", name, batch[BATCHES / 2]);
}

static int g_request[2], g_reply[2];
static sem_t g_ask, g_answer;
static int g_stop;

static void *pipe_service(void *cpu) {
    char byte;
    run_on((int)(long)cpu);
    while (read(g_request[0], &byte, 1) == 1 && byte != 0 && write(g_reply[1], &byte, 1) == 1) {}
    return NULL;
}

static void *futex_service(void *cpu) {
    run_on((int)(long)cpu);
    for (;;) {
        sem_wait(&g_ask);
        if (g_stop) return NULL;
        sem_post(&g_answer);
    }
}

static void system_call(void) { (void)syscall(SYS_getppid); }
static void yield(void) { sched_yield(); }
static void move(void) { run_on(1); run_on(0); }
static void futex_round_trip(void) { sem_post(&g_ask); sem_wait(&g_answer); }
static void pipe_round_trip(void) {
    char byte = 1;
    if (write(g_request[1], &byte, 1) != 1 || read(g_reply[0], &byte, 1) != 1)
        puts("LINUX_BENCH: FAILED pipe");
}

static long g_thread_cpu;

static void *nothing(void *cpu) {
    if ((long)cpu != 0) run_on((int)(long)cpu);
    return NULL;
}

static void thread_start_and_join(void) {
    pthread_t thread;
    if (pthread_create(&thread, NULL, nothing, (void *)g_thread_cpu) != 0 ||
        pthread_join(thread, NULL) != 0) puts("LINUX_BENCH: FAILED thread");
}

static void program_start_and_end(void) {
    char *const arguments[] = {"init", "end", NULL};
    char *const environment[] = {NULL};
    pid_t program;
    if (posix_spawn(&program, "/init", NULL, NULL, arguments, environment) != 0 ||
        waitpid(program, NULL, 0) != program) puts("LINUX_BENCH: FAILED program");
}

/* The same work as in quality/benchmarks/user/parallel_bench.c. The kernel places the threads. */
#define PARTS 48L
static long g_threads;

static __attribute__((aligned(1024))) void *work(void *result) {
    for (long i = 0; i < PARTS / g_threads; ++i) *(volatile uint64_t *)result += bh_compute_checksum();
    return NULL;
}

static void compute_together(void) {
    static uint64_t results[4];
    pthread_t threads[4];
    for (long i = 0; i < g_threads; ++i)
        if (pthread_create(&threads[i], NULL, work, &results[i]) != 0) puts("LINUX_BENCH: FAILED thread");
    for (long i = 0; i < g_threads; ++i) pthread_join(threads[i], NULL);
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "end") == 0) return 0; /* started by program_start_and_end() */
    static const char *const where[] = {"same_cpu", "other_cpu"};
    char name[64];
    const char end = 0;
    setvbuf(stdout, NULL, _IOLBF, 0);
    run_on(0);
    measure("syscall", 2000, system_call);
    measure("yield", 2000, yield);
    measure("thread_move.there_and_back", 100, move);
    measure("program_start_and_end", 20, program_start_and_end);
    for (long cpu = 0; cpu < 2; ++cpu) {
        g_thread_cpu = cpu;
        snprintf(name, sizeof(name), "thread_start_and_join.%s", where[cpu]);
        measure(name, 100, thread_start_and_join);
        pthread_t service;
        if (pipe(g_request) != 0 || pipe(g_reply) != 0) puts("LINUX_BENCH: FAILED pipe");
        pthread_create(&service, NULL, pipe_service, (void *)cpu);
        usleep(50000);
        snprintf(name, sizeof(name), "pipe_round_trip.%s", where[cpu]);
        measure(name, 300, pipe_round_trip);
        if (write(g_request[1], &end, 1) != 1) puts("LINUX_BENCH: FAILED pipe");
        pthread_join(service, NULL);

        /* As with a service on Bharat-OS, the CPU changes the address space for this one */
        const pid_t program = fork();
        if (program == 0) {
            pipe_service((void *)cpu);
            _exit(0);
        }
        usleep(50000);
        snprintf(name, sizeof(name), "pipe_between_programs.%s", where[cpu]);
        measure(name, 300, pipe_round_trip);
        if (program < 0 || write(g_request[1], &end, 1) != 1 || waitpid(program, NULL, 0) != program)
            puts("LINUX_BENCH: FAILED fork");

        g_stop = 0;
        sem_init(&g_ask, 0, 0);
        sem_init(&g_answer, 0, 0);
        pthread_create(&service, NULL, futex_service, (void *)cpu);
        usleep(50000);
        snprintf(name, sizeof(name), "futex_round_trip.%s", where[cpu]);
        measure(name, 300, futex_round_trip);
        g_stop = 1;
        sem_post(&g_ask);
        pthread_join(service, NULL);
    }
    cpu_set_t all;
    memset(&all, 0xFF, sizeof(all));
    if (sched_setaffinity(0, sizeof(all), &all) != 0) puts("LINUX_BENCH: FAILED affinity");
    for (g_threads = 1; g_threads <= 4; ++g_threads) {
        snprintf(name, sizeof(name), "compute_together.threads_%ld", g_threads);
        measure(name, 1, compute_together);
    }
    puts("LINUX_BENCH: DONE");
    for (;;) pause(); /* idle from here on */
}
