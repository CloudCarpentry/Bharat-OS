#include <bharat/bsys/backend.h>
#include <bharat/libc/start.h>
#include <errno.h>
#include <string.h>
#include <thread_user.h>
#include <time.h>
#include <unistd.h>

#include "check.h"
#include "reference.h"

/* The backend of native programs, on a small imitation of the kernel */
extern const bh_bsys_backend_ops_t bh_libc_native_backend;

static const bh_bsys_backend_ops_t *g_linux;

#define PROCESS_CAP 0x77U
#define MOST_MAPPINGS 64U
#define KERNEL_CHOICE 0x90000000U /* where memory objects of an MPU build are */

static struct {
    struct { uintptr_t address; uint64_t length; uint32_t cap; } mappings[MOST_MAPPINGS];
    bool is_mpu;       /* no reservation, and only powers of two */
    uint64_t limit;    /* of one mapping */
    bool cannot_unmap;
    uint64_t now;
    uint32_t sleeps;
    char text[14000];
    uint32_t length;
    const uint32_t *waited;
    const uint32_t *woken;
} g_kernel = {.limit = UINT64_MAX};

static uint32_t mapped(void) {
    uint32_t count = 0;
    for (uint32_t i = 0; i < MOST_MAPPINGS; ++i) count += g_kernel.mappings[i].length != 0U;
    return count;
}

static long add_mapping(uintptr_t address, uint64_t length, uint32_t cap) {
    if (address % 4096U != 0U || length == 0U || length % 4096U != 0U)
        return BH_ERR_INVALID_ARGUMENT;
    if (g_kernel.is_mpu && (length & (length - 1U)) != 0U) return BH_ERR_INVALID_ARGUMENT;
    if (length > g_kernel.limit) return BH_ERR_NO_MEMORY;
    uint32_t free_one = MOST_MAPPINGS;
    for (uint32_t i = 0; i < MOST_MAPPINGS; ++i) {
        const uintptr_t start = g_kernel.mappings[i].address;
        const uint64_t size = g_kernel.mappings[i].length;
        if (size == 0U) {
            free_one = i;
        } else if (address < start + size && start < address + length) {
            return BH_ERR_BAD_STATE;
        }
    }
    CHECK(free_one != MOST_MAPPINGS);
    CHECK(ref_map(address, length));
    g_kernel.mappings[free_one].address = address;
    g_kernel.mappings[free_one].length = length;
    g_kernel.mappings[free_one].cap = cap;
    return 0;
}

static long remove_mapping(uint32_t i) {
    if (g_kernel.cannot_unmap) return BH_ERR_TIMEOUT;
    ref_unmap(g_kernel.mappings[i].address, g_kernel.mappings[i].length);
    g_kernel.mappings[i].length = 0U;
    return 0;
}

static long invoke(const bharat_sys_cap_invoke_args_t *args) {
    static uint64_t created;
    static uint32_t next_cap = 0x100U;
    static uintptr_t next_address = KERNEL_CHOICE;
    const void *arg0 = (const void *)(uintptr_t)args->arg0;
    const bh_vm_request_t *vm = arg0;
    if (args->opcode == BH_CAP_OP_CLOSE) {
        for (uint32_t i = 0; i < MOST_MAPPINGS; ++i) {
            if (g_kernel.mappings[i].length != 0U && g_kernel.mappings[i].cap == args->cap_id)
                return remove_mapping(i);
        }
        return g_kernel.is_mpu ? 0 : BH_ERR_BAD_CAPABILITY;
    }
    CHECK(args->cap_id == PROCESS_CAP);
    switch (args->opcode) {
    case BH_VM_OP_PROCESS_RESERVE:
        if (g_kernel.is_mpu) return BH_ERR_NOT_SUPPORTED;
        CHECK(vm->protection == (BH_VM_PROT_READ | BH_VM_PROT_WRITE));
        CHECK(vm->address >= 0x50000000U && vm->address + vm->length <= 0x60000000U);
        return add_mapping((uintptr_t)vm->address, vm->length, 0U);
    case BH_VM_OP_PROCESS_UNMAP:
        for (uint32_t i = 0; i < MOST_MAPPINGS; ++i) {
            if (g_kernel.mappings[i].address == vm->address &&
                g_kernel.mappings[i].length == vm->length) return remove_mapping(i);
        }
        return BH_ERR_NOT_FOUND;
    case BH_MEMORY_OP_CREATE: {
        created = ((const bh_memory_request_t *)arg0)->length;
        if ((created & (created - 1U)) != 0U) return BH_ERR_INVALID_ARGUMENT;
        ((bh_memory_result_t *)(uintptr_t)args->arg1)->memory_cap = ++next_cap;
        return 0;
    }
    case BH_VM_OP_PROCESS_MAP: {
        CHECK(vm->address == 0U && vm->length == created && vm->backing_cap == next_cap);
        const long status = add_mapping(next_address, vm->length, next_cap);
        if (status != 0) return status;
        ((bh_vm_result_t *)(uintptr_t)args->arg1)->address = next_address;
        next_address += vm->length;
        return 0;
    }
    case BH_PROCESS_OP_WAIT_WORD:
        g_kernel.waited = (const uint32_t *)(uintptr_t)
                              ((const bh_wait_request_t *)arg0)->address;
        return 0;
    case BH_PROCESS_OP_WAKE_WORD:
        g_kernel.woken = arg0;
        CHECK(args->arg1 == 1U);
        return 0;
    default:
        CHECK(!"known operation");
        return 0;
    }
}

long bh_syscall(long number, long arg1, long arg2, long arg3, long arg4, long arg5, long arg6) {
    (void)arg4;
    (void)arg5;
    (void)arg6;
    switch (number) {
    case SYSCALL_CAPABILITY_INVOKE:
        return invoke((const bharat_sys_cap_invoke_args_t *)arg1);
    case SYSCALL_WRITE:
        if (arg1 == 2) { /* what CHECK() says */
            uint32_t written = 0;
            (void)g_linux->write(2U, (const void *)arg2, (uint32_t)arg3, &written);
            return (long)written;
        }
        if (arg1 != 1 || arg3 > 4096) return BH_ERR_INVALID_ARGUMENT;
        CHECK(g_kernel.length + (uint32_t)arg3 <= sizeof(g_kernel.text));
        memcpy(g_kernel.text + g_kernel.length, (const void *)arg2, (size_t)arg3);
        g_kernel.length += (uint32_t)arg3;
        return arg3;
    case SYSCALL_THREAD_EXIT:
        g_linux->process_exit((int32_t)arg1);
        return 0;
    case SYSCALL_TIME_GET:
        CHECK(arg1 == 1);
        *(uint64_t *)arg2 = g_kernel.now;
        return 0;
    case SYSCALL_SCHED_SLEEP:
        /* Wakes up too early the first time */
        g_kernel.now += (uint64_t)arg1 * 1000000U - (g_kernel.sleeps++ == 0U ? 2000000U : 0U);
        return 0;
    default:
        CHECK(!"known system call");
        return 0;
    }
}

static void use_heap(void) {
    void *blocks[20];
    for (unsigned round = 0; round < 3U; ++round) {
        for (unsigned i = 0; i < 20U; ++i) {
            blocks[i] = malloc(100000U * (i % 5U + 1U));
            CHECK(blocks[i] != NULL);
            memset(blocks[i], (int)i, 100000U * (i % 5U + 1U));
        }
        CHECK(mapped() > 1U);
        for (unsigned i = 0; i < 20U; ++i) {
            const uint8_t *block = blocks[(i * 7U) % 20U];
            CHECK(block[0] == (i * 7U) % 20U && block[99999] == block[0]);
            free(blocks[(i * 7U) % 20U]);
        }
        CHECK(mapped() == 1U); /* and no gap was lost */
    }
}

int main(void) {
    const bh_bsys_backend_ops_t *native = &bh_libc_native_backend;
    static char large[9000];
    g_linux = bh_bsys_get_backend();
    bh_libc_start(PROCESS_CAP);
    bh_bsys_register_backend(native);

    /* The kernel takes 4096 bytes at a time, and only for the console */
    memset(large, 'x', sizeof(large));
    CHECK(fwrite(large, 1U, sizeof(large), stdout) == sizeof(large));
    CHECK(g_kernel.length == sizeof(large) && memcmp(g_kernel.text, large, sizeof(large)) == 0);
    CHECK(write(1, large, 5000U) == 4096 && write(5, large, 1U) == -1 && errno == EBADF);
    CHECK(read(0, large, 1U) == -1 && errno == ENOSYS && close(1) == -1 && errno == ENOSYS);
    CHECK(isatty(1) == 1 && isatty(2) == 1 && isatty(3) == 0 && errno == EBADF);
    CHECK(getpid() == -1 && errno == ENOSYS);

    struct timespec time = {0};
    g_kernel.now = 12000000034U;
    CHECK(clock_gettime(CLOCK_MONOTONIC, &time) == 0 && time.tv_sec == 12 && time.tv_nsec == 34);
    CHECK(clock_gettime(CLOCK_REALTIME, &time) == -1 && errno == EINVAL);
    const struct timespec pause = {.tv_sec = 1, .tv_nsec = 500000001};
    CHECK(nanosleep(&pause, &time) == 0 && time.tv_sec == 0 && time.tv_nsec == 0);
    CHECK(g_kernel.now >= 13500000035U && g_kernel.now < 13503000035U && g_kernel.sleeps == 2U);
    const struct timespec none = {0, 0};
    CHECK(nanosleep(&none, NULL) == 0 && g_kernel.sleeps == 2U);

    const uint32_t word = 5U;
    native->wait(&word, 5U);
    native->wake(&word);
    CHECK(g_kernel.waited == &word && g_kernel.woken == &word);

    use_heap();
    errno = 0;
    CHECK(malloc(0x10000000U) == NULL && errno == ENOMEM); /* more than there is room for */
    void *half = malloc(0x9000000U);
    CHECK(half != NULL && malloc(0x9000000U) == NULL);
    free(half);

    /* Too little memory for what the heap wants, but enough for the block */
    g_kernel.limit = 0x11000U;
    void *first = malloc(60000U);
    void *second = malloc(60000U);
    CHECK(first != NULL && second != NULL);
    CHECK(malloc(80000U) == NULL && errno == ENOMEM);
    /* A CPU did not answer, so the memory is still there */
    g_kernel.cannot_unmap = true;
    const uint32_t before = mapped();
    free(first);
    free(second);
    CHECK(mapped() == before);
    first = malloc(60000U);
    CHECK(first != NULL && mapped() == before);
    memset(first, 1, 60000U);
    g_kernel.cannot_unmap = false;
    g_kernel.limit = UINT64_MAX;
    free(first);

    /* The kernel of an MPU build chooses the address */
    g_kernel.is_mpu = true;
    use_heap();
    return 0;
}
