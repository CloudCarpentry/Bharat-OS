/* The backend on Linux, for tests. It is compiled without host_names.h, so malloc() and the
 * others are those of the system. */
#define _GNU_SOURCE
#include <bharat/bsys/backend.h>
#include <limits.h>
#include <linux/futex.h>
#include <stddef.h>
#include <sys/syscall.h>

#include <errno.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

static int32_t host_write(uint32_t handle, const void *buffer, uint32_t length,
                          uint32_t *written) {
  ssize_t rc = write((int)handle, buffer, (size_t)length);
  if (rc < 0)
    return -errno;
  if (written)
    *written = (uint32_t)rc;
  return 0;
}

static int32_t host_read(uint32_t handle, void *buffer, uint32_t capacity,
                         uint32_t *received) {
  ssize_t rc = read((int)handle, buffer, (size_t)capacity);
  if (rc < 0)
    return -errno;
  if (received)
    *received = (uint32_t)rc;
  return 0;
}

static int32_t host_close(uint32_t handle) {
  int rc = close((int)handle);
  return (rc == 0) ? 0 : -errno;
}

static int32_t host_clock_gettime(uint32_t clock_id,
                                  bh_bsys_timespec_t *out_time) {
  struct timespec ts;
  int rc = clock_gettime((clockid_t)clock_id, &ts);
  if (rc == 0 && out_time) {
    out_time->tv_sec = ts.tv_sec;
    out_time->tv_nsec = ts.tv_nsec;
    return 0;
  }
  return -errno;
}

static int32_t host_nanosleep(const bh_bsys_timespec_t *request,
                              bh_bsys_timespec_t *remaining) {
  struct timespec req = {(time_t)request->tv_sec, (long)request->tv_nsec};
  struct timespec rem = {0, 0};
  if (nanosleep(&req, &rem) == 0)
    return 0;
  if (remaining) {
    remaining->tv_sec = (uint64_t)rem.tv_sec;
    remaining->tv_nsec = (uint64_t)rem.tv_nsec;
  }
  return -errno;
}

static int32_t host_sleep_until(uint64_t deadline_ticks) {
  struct timespec now;
  bh_bsys_timespec_t delay;

  if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
    return -errno;
  const uint64_t nsec_per_sec = (uint64_t)1000000000U;
  uint64_t now_ns = (uint64_t)now.tv_sec * nsec_per_sec + (uint64_t)now.tv_nsec;
  if (deadline_ticks <= now_ns)
    return 0;
  delay.tv_sec = (deadline_ticks - now_ns) / nsec_per_sec;
  delay.tv_nsec = (deadline_ticks - now_ns) % nsec_per_sec;
  return host_nanosleep(&delay, NULL);
}

static int32_t host_process_id(uint32_t *out_process_id) {
  pid_t pid = getpid();
  if (pid < 0)
    return -errno;
  *out_process_id = (uint32_t)pid;
  return 0;
}

static int32_t host_isatty(uint32_t handle, uint32_t *out_is_tty) {
  int rc = isatty((int)handle);
  if (rc == 0 && errno != 0)
    return -errno;
  *out_is_tty = rc != 0;
  return 0;
}

/* From the system's malloc(), so that a sanitizer sees an access outside the region */
static int32_t host_heap_grow(size_t minimum, size_t wanted, void **out_base, size_t *out_size) {
  (void)minimum;
  *out_base = malloc(wanted);
  *out_size = wanted;
  return *out_base != NULL ? 0 : -ENOMEM;
}

static int32_t host_heap_shrink(void *base) {
  free(base);
  return 0;
}

static void host_wait(const uint32_t *word, uint32_t expected) {
  (void)syscall(SYS_futex, word, FUTEX_WAIT_PRIVATE, expected, NULL, NULL, 0);
}

static void host_wake(const uint32_t *word) {
  (void)syscall(SYS_futex, word, FUTEX_WAKE_PRIVATE, 1, NULL, NULL, 0);
}

static void host_process_exit(int32_t status) { exit(status); }

const bh_bsys_backend_ops_t bh_libc_default_backend = {
    .abi_version = 1,
    .structure_size = sizeof(bh_bsys_backend_ops_t),
    .write = host_write,
    .read = host_read,
    .close = host_close,
    .clock_gettime = host_clock_gettime,
    .sleep_until = host_sleep_until,
    .process_exit = host_process_exit,
    .nanosleep = host_nanosleep,
    .process_id = host_process_id,
    .isatty = host_isatty,
    .heap_grow = host_heap_grow,
    .heap_shrink = host_heap_shrink,
    .wait = host_wait,
    .wake = host_wake};
