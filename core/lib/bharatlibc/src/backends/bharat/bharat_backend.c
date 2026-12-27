#include <bharat/bsys/backend.h>
#include <bharat/libc/start.h>
#include <bharat/uapi/syscall/bh_syscall_numbers.h>
#include <bharat/uapi/syscall/bh_syscall_status.h>
#include <bharat/uapi/time/time.h>
#include <bharat/vm/memory.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <thread_user.h>

/* bootstrap.self_process_cap of the program */
static uint32_t g_process_cap;

void bh_libc_start(uint32_t process_cap) { g_process_cap = process_cap; }

static int32_t error_of(long status) {
    switch (status) {
    case BH_OK: return 0;
    case BH_ERR_INVALID_ARGUMENT:
    case BH_ERR_BAD_STATE: return -EINVAL;
    case BH_ERR_INVALID_SYSCALL:
    case BH_ERR_NOT_SUPPORTED: return -ENOSYS;
    case BH_ERR_ACCESS_DENIED:
    case BH_ERR_INSUFFICIENT_RIGHTS: return -EACCES;
    case BH_ERR_FAULT: return -EFAULT;
    case BH_ERR_NO_MEMORY:
    case BH_ERR_RESOURCE_EXHAUSTED: return -ENOMEM;
    case BH_ERR_TRY_AGAIN:
    case BH_ERR_BUFFER_FULL: return -EAGAIN;
    case BH_ERR_INTERRUPTED: return -EINTR;
    case BH_ERR_TIMEOUT: return -ETIMEDOUT;
    case BH_ERR_OVERFLOW: return -EOVERFLOW;
    case BH_ERR_BAD_CAPABILITY:
    case BH_ERR_STALE_CAPABILITY:
    case BH_ERR_WRONG_TYPE: return -EBADF;
    case BH_ERR_CHANNEL_CLOSED: return -EPIPE;
    case BH_ERR_NOT_FOUND: return -ENOENT;
    default: return -EIO;
    }
}

/* ---- Console and time ---- */

#define MOST_AT_ONCE 4096U /* the kernel refuses more */

static bool is_console(uint32_t handle) { return handle == 1U || handle == 2U; }

static int32_t native_write(uint32_t handle, const void *data, uint32_t length,
                            uint32_t *written) {
    *written = 0U;
    if (!is_console(handle)) return -EBADF;
    if (length > MOST_AT_ONCE) length = MOST_AT_ONCE;
    const long result = bh_syscall(BH_SYS_WRITE, (long)handle, (long)(uintptr_t)data,
                                   (long)length, 0, 0, 0);
    if (result < 0) return error_of(result);
    *written = (uint32_t)result;
    return 0;
}

static int32_t native_read(uint32_t handle, void *buffer, uint32_t capacity, uint32_t *received) {
    (void)handle;
    (void)buffer;
    (void)capacity;
    *received = 0U;
    return -ENOSYS;
}

static int32_t native_close(uint32_t handle) {
    (void)handle;
    return -ENOSYS;
}

static int32_t native_isatty(uint32_t handle, uint32_t *out_is_tty) {
    *out_is_tty = is_console(handle) ? 1U : 0U;
    return is_console(handle) ? 0 : -EBADF;
}

static int32_t now_ns(uint64_t *out) {
    return error_of(bh_syscall(BH_SYS_TIME_GET, BH_CLOCK_MONOTONIC, (long)(uintptr_t)out,
                               0, 0, 0, 0));
}

static int32_t native_clock_gettime(uint32_t clock_id, bh_bsys_timespec_t *out_time) {
    uint64_t now = 0;
    if (clock_id != BH_CLOCK_MONOTONIC) return -EINVAL;
    const int32_t status = now_ns(&now);
    if (status != 0) return status;
    *out_time = (bh_bsys_timespec_t){.tv_sec = now / BH_NS_PER_SEC,
                                     .tv_nsec = now % BH_NS_PER_SEC};
    return 0;
}

/* deadline: nanoseconds of the monotonic clock */
static int32_t native_sleep_until(uint64_t deadline) {
    const uint64_t ns_per_ms = BH_NS_PER_SEC / 1000U;
    for (;;) {
        uint64_t now = 0;
        const int32_t status = now_ns(&now);
        if (status != 0) return status;
        if (now >= deadline) return 0;
        uint64_t ms = (deadline - now - 1U) / ns_per_ms + 1U;
        if (ms > INT32_MAX) ms = INT32_MAX;
        const long result = bh_syscall(BH_SYS_SCHED_SLEEP, (long)ms, 0, 0, 0, 0, 0);
        if (result != 0) return error_of(result);
    }
}

static int32_t native_nanosleep(const bh_bsys_timespec_t *request, bh_bsys_timespec_t *remaining) {
    uint64_t now = 0;
    uint64_t length = 0;
    uint64_t deadline = 0;
    if (remaining != NULL) *remaining = (bh_bsys_timespec_t){0, 0};
    const int32_t status = now_ns(&now);
    if (status != 0) return status;
    if (__builtin_mul_overflow(request->tv_sec, (uint64_t)BH_NS_PER_SEC, &length) ||
        __builtin_add_overflow(length, request->tv_nsec, &length) ||
        __builtin_add_overflow(now, length, &deadline)) deadline = UINT64_MAX;
    return native_sleep_until(deadline);
}

/* ---- Program and threads ---- */

static int32_t native_process_id(uint32_t *out_process_id) {
    *out_process_id = 0U;
    return -ENOSYS;
}

static void native_exit(int32_t status) { bh_process_exit(g_process_cap, status); }

static void native_wait(const uint32_t *word, uint32_t expected) {
    (void)bh_thread_wait(g_process_cap, word, expected, BH_WAIT_FOREVER);
}

static void native_wake(const uint32_t *word) { (void)bh_thread_wake(g_process_cap, word, 1U); }

/* ---- Heap ---- */

/* Reserved for the heap in the address space of every native program */
#if defined(__arm__) /* where the kernel uses 0x40000000 to 0x60000000 */
#define HEAP_START UINT64_C(0x10000000)
#define HEAP_END UINT64_C(0x20000000)
#else
#define HEAP_START UINT64_C(0x50000000)
#define HEAP_END UINT64_C(0x60000000)
#endif
#define PAGE ((size_t)4096U)

/* At the start of each region. The list is in the order of the addresses. */
typedef struct region {
    _Alignas(16) bh_private_memory_t memory;
    struct region *next;
} region_t;

static region_t *g_regions; /* malloc() calls the functions below under its lock */

static size_t next_power_of_two(size_t value) {
    size_t power = PAGE;
    while (power < value) power *= 2U;
    return power;
}

static region_t *reserve(size_t length) {
    /* The first gap that is large enough */
    uint64_t address = HEAP_START;
    for (const region_t *region = g_regions; region != NULL; region = region->next) {
        const uint64_t start = (uintptr_t)region;
        const uint64_t end = start + region->memory.length;
        if (end <= HEAP_START) continue; /* on an MPU build, where the kernel chooses */
        if (start >= address && start - address >= length) break;
        address = end;
    }
    if (address > HEAP_END || HEAP_END - address < length) return NULL;

    bh_private_memory_t memory;
    if (bh_private_reserve(g_process_cap, address, length, BH_VM_PROT_READ | BH_VM_PROT_WRITE,
                           &memory) != 0) return NULL;
    region_t *region = memory.address;
    region->memory = memory;
    return region;
}

/* The link that points, or would point, to the region */
static region_t **link_of(const region_t *region) {
    region_t **link = &g_regions;
    while (*link != NULL && (uintptr_t)*link < (uintptr_t)region) link = &(*link)->next;
    return link;
}

static void add_to_list(region_t *region) {
    region_t **link = link_of(region);
    region->next = *link;
    *link = region;
}

static int32_t native_heap_grow(size_t minimum, size_t wanted, void **out_base,
                                size_t *out_size) {
    if (minimum > (size_t)(HEAP_END - HEAP_START)) return -ENOMEM;
    minimum = (minimum + sizeof(region_t) + PAGE - 1U) & ~(PAGE - 1U);
    wanted = (wanted + PAGE - 1U) & ~(PAGE - 1U);
    if (wanted < minimum) wanted = minimum;
    /* Some protection units have only regions with the length of a power of two */
    region_t *region = reserve(wanted);
    if (region == NULL) region = reserve(next_power_of_two(wanted));
    if (region == NULL) region = reserve(minimum);
    if (region == NULL) region = reserve(next_power_of_two(minimum));
    if (region == NULL) return -ENOMEM;
    add_to_list(region);
    *out_base = region + 1;
    *out_size = (size_t)region->memory.length - sizeof(region_t);
    return 0;
}

static int32_t native_heap_shrink(void *base) {
    region_t *region = (region_t *)base - 1;
    const bh_private_memory_t memory = region->memory;
    *link_of(region) = region->next; /* it can no longer be read after the release */
    const long status = bh_private_release(g_process_cap, &memory);
    if (status != 0) add_to_list(region);
    return error_of(status);
}

const bh_bsys_backend_ops_t bh_libc_default_backend = {
    .abi_version = 1U,
    .structure_size = sizeof(bh_bsys_backend_ops_t),
    .write = native_write,
    .read = native_read,
    .close = native_close,
    .clock_gettime = native_clock_gettime,
    .sleep_until = native_sleep_until,
    .process_exit = native_exit,
    .nanosleep = native_nanosleep,
    .process_id = native_process_id,
    .isatty = native_isatty,
    .heap_grow = native_heap_grow,
    .heap_shrink = native_heap_shrink,
    .wait = native_wait,
    .wake = native_wake,
};
