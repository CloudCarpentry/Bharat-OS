#include "files.h"

#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>

#define SENT_BYTES 50000U /* more than a pipe holds on Bharat-OS, so the writer has to wait */
#define SENT_AT_ONCE 20000U
#define READ_AT_ONCE 3000U
#define RECORDS 300U
#define RECORD_BYTES 100U
#define WAIT_MS 20
#define WAIT_MAX_MS 5000

static long long now_ms(void) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return -1;
    return now.tv_sec * 1000LL + now.tv_nsec / 1000000L;
}

static void sleep_ms(long ms) {
    const struct timespec length = {.tv_nsec = ms * 1000000L};
    (void)nanosleep(&length, NULL);
}

static int took_about(long long start) {
    const long long passed = now_ms() - start;
    return passed >= WAIT_MS - 1 && passed < WAIT_MAX_MS;
}

static unsigned char byte_at(size_t i) { return (unsigned char)(i * 7U + i / 256U); }

static void *send_all(void *argument) {
    static unsigned char bytes[SENT_BYTES];
    const int fd = *(const int *)argument;
    for (size_t i = 0; i < SENT_BYTES; ++i) bytes[i] = byte_at(i);
    size_t sent = 0;
    while (sent < SENT_BYTES) {
        const size_t left = SENT_BYTES - sent;
        const size_t part = left < SENT_AT_ONCE ? left : SENT_AT_ONCE;
        if (write(fd, bytes + sent, part) != (ssize_t)part) break;
        sent += part;
    }
    return close(fd) == 0 && sent == SENT_BYTES ? argument : NULL;
}

/* The reader is slower at first, then faster, and stops when the last writer has closed */
static int pipe_carries_all(void) {
    static unsigned char bytes[READ_AT_ONCE];
    int ends[2];
    pthread_t writer;
    void *result = NULL;
    if (pipe(ends) != 0 || pthread_create(&writer, NULL, send_all, &ends[1]) != 0) return 0;
    sleep_ms(WAIT_MS);
    size_t received = 0;
    int ok = 1;
    ssize_t part;
    while ((part = read(ends[0], bytes, sizeof(bytes))) > 0) {
        for (ssize_t i = 0; i < part; ++i) ok = ok && bytes[i] == byte_at(received + (size_t)i);
        received += (size_t)part;
    }
    return pthread_join(writer, &result) == 0 && result && ok && part == 0 &&
           received == SENT_BYTES && close(ends[0]) == 0;
}

static int g_records[2];

static void *send_records(void *argument) {
    char record[RECORD_BYTES];
    memset(record, (int)(size_t)argument, sizeof(record));
    for (unsigned i = 0; i < RECORDS; ++i)
        if (write(g_records[1], record, sizeof(record)) != (ssize_t)sizeof(record)) return NULL;
    return argument;
}

/* What two threads write at the same time does not get mixed */
static int small_writes_stay_whole(void) {
    pthread_t writers[2];
    char record[RECORD_BYTES];
    if (pipe(g_records) != 0) return 0;
    for (size_t i = 0; i < 2U; ++i)
        if (pthread_create(&writers[i], NULL, send_records, (void *)(i + 1U)) != 0) return 0;
    unsigned count[3] = {0};
    for (unsigned i = 0; i < 2U * RECORDS; ++i) {
        if (read(g_records[0], record, sizeof(record)) != (ssize_t)sizeof(record)) return 0;
        for (size_t k = 1; k < sizeof(record); ++k) if (record[k] != record[0]) return 0;
        if (record[0] != 1 && record[0] != 2) return 0;
        ++count[(int)record[0]];
    }
    for (size_t i = 0; i < 2U; ++i) if (pthread_join(writers[i], NULL) != 0) return 0;
    return count[1] == RECORDS && count[2] == RECORDS && close(g_records[0]) == 0 &&
           close(g_records[1]) == 0;
}

/* An end is closed when the last file of it is, as after dup() */
static int ends_close_with_last_file(void) {
    int ends[2];
    char byte = 'x';
    if (pipe(ends) != 0) return 0;
    const int writer = dup(ends[1]);
    const int reader = dup(ends[0]);
    int ok = writer >= 0 && reader >= 0 && close(ends[1]) == 0 && close(ends[0]) == 0 &&
             write(writer, &byte, 1) == 1 && read(reader, &byte, 1) == 1;
    struct pollfd look = {.fd = reader, .events = POLLIN};
    ok = ok && poll(&look, 1, 0) == 0 && close(writer) == 0 && poll(&look, 1, 0) == 1 &&
         (look.revents & POLLHUP) != 0 && read(reader, &byte, 1) == 0 && close(reader) == 0;
    if (signal(SIGPIPE, SIG_IGN) == SIG_ERR || pipe(ends) != 0 || close(ends[0]) != 0) return 0;
    ok = ok && write(ends[1], &byte, 1) == -1 && errno == EPIPE;
    return close(ends[1]) == 0 && ok;
}

static void *add_later(void *argument) {
    const uint64_t one = 1;
    sleep_ms(WAIT_MS);
    return write(*(const int *)argument, &one, sizeof(one)) == (ssize_t)sizeof(one) ? argument : NULL;
}

typedef int (*wait_fn)(int fd);

static int wait_by_read(int fd) { return fd >= 0; }

static int wait_by_poll(int fd) {
    struct pollfd files[2] = {{.fd = -1, .events = POLLIN}, {.fd = fd, .events = POLLIN}};
    return poll(files, 2, WAIT_MAX_MS) == 1 && files[0].revents == 0 && files[1].revents == POLLIN;
}

static int wait_by_epoll(int fd) {
    struct epoll_event event = {.events = EPOLLIN, .data.fd = fd};
    const int set = epoll_create1(0);
    const int ok = set >= 0 && epoll_ctl(set, EPOLL_CTL_ADD, fd, &event) == 0 &&
                   epoll_wait(set, &event, 1, WAIT_MAX_MS) == 1 && event.data.fd == fd;
    return close(set) == 0 && ok;
}

static const wait_fn g_ways[] = {wait_by_read, wait_by_poll, wait_by_epoll};
#define WAYS (sizeof(g_ways) / sizeof(g_ways[0]))

static int event_wakes(void) {
    int fd = eventfd(0, 0);
    int ok = fd >= 0;
    for (size_t i = 0; i < WAYS && ok; ++i) {
        const long long start = now_ms();
        pthread_t thread;
        uint64_t value = 0;
        if (pthread_create(&thread, NULL, add_later, &fd) != 0) return 0;
        ok = g_ways[i](fd) && read(fd, &value, sizeof(value)) == (ssize_t)sizeof(value) &&
             value == 1U && took_about(start);
        ok = pthread_join(thread, NULL) == 0 && ok;
    }
    return ok && close(fd) == 0;
}

static int timer_wakes(void) {
    const struct itimerspec once = {.it_value.tv_nsec = WAIT_MS * 1000000L};
    const int fd = timerfd_create(CLOCK_MONOTONIC, 0);
    int ok = fd >= 0;
    for (size_t i = 0; i < WAYS && ok; ++i) {
        const long long start = now_ms();
        uint64_t times = 0;
        ok = timerfd_settime(fd, 0, &once, NULL) == 0 && g_ways[i](fd) &&
             read(fd, &times, sizeof(times)) == (ssize_t)sizeof(times) && times == 1U &&
             took_about(start);
    }
    return ok && close(fd) == 0;
}

static int waits_end_in_time(void) {
    struct epoll_event event = {.events = EPOLLIN};
    int ends[2];
    const int set = epoll_create1(0);
    if (set < 0 || pipe(ends) != 0 || epoll_ctl(set, EPOLL_CTL_ADD, ends[0], &event) != 0) return 0;
    long long start = now_ms();
    struct pollfd file = {.fd = ends[0], .events = POLLIN};
    if (poll(&file, 1, WAIT_MS) != 0 || !took_about(start)) return 0;
    start = now_ms();
    return epoll_wait(set, &event, 1, WAIT_MS) == 0 && took_about(start) && close(set) == 0 &&
           close(ends[0]) == 0 && close(ends[1]) == 0;
}

const char *files_failed_step(void) {
    if (!pipe_carries_all()) return "a pipe between threads";
    if (!small_writes_stay_whole()) return "small writes to a pipe";
    if (!ends_close_with_last_file()) return "closing the ends of a pipe";
    if (!event_wakes()) return "waiting for an event";
    if (!timer_wakes()) return "waiting for a timer";
    if (!waits_end_in_time()) return "waiting for a file with a time";
    return NULL;
}

static int g_never[2];

static void *read_forever(void *argument) {
    char byte;
    while (read(g_never[0], &byte, 1) == 1) {}
    return argument;
}

static void *poll_forever(void *argument) {
    struct pollfd file = {.fd = g_never[0], .events = POLLIN};
    while (poll(&file, 1, -1) == 0) {}
    return argument;
}

int files_wait_forever(void) {
    pthread_t thread;
    return pipe(g_never) == 0 && pthread_create(&thread, NULL, read_forever, NULL) == 0 &&
           pthread_create(&thread, NULL, poll_forever, NULL) == 0;
}
