#ifndef BHARAT_EXECUTABLE_CHECK_H
#define BHARAT_EXECUTABLE_CHECK_H

#include <bharat/uapi/syscall/bh_syscall_status.h>
#include <shared_memory_check.h>

/*
 * Executable images: what the kernel must refuse, an image of a module of the boot image, and one
 * from the memory of the caller. For init and rt-supervisor, which hold the bootstrap authority.
 */

#define BH_EXECUTABLE_CHECK_ROUNDS 40U /* so many that images which stay behind are noticed */
#define BH_EXECUTABLE_CHECK_TICKS 5000U

/* An ELF file with one segment, whose code is zeros: no CPU gets far with that */
typedef struct {
    struct {
        uint8_t ident[16];
        uint16_t type, machine;
        uint32_t version;
        uintptr_t entry, program_headers, section_headers;
        uint32_t flags;
        uint16_t header_size, program_header_size, program_header_count;
        uint16_t section_header_size, section_header_count, section_names;
    } header;
    struct {
        uint32_t type;
#if UINTPTR_MAX > UINT32_MAX
        uint32_t flags;
        uint64_t offset, address, physical, file_size, memory_size;
#else
        uint32_t offset, address, physical, file_size, memory_size;
        uint32_t flags;
#endif
        uintptr_t alignment;
    } segment;
    uint32_t code[16];
} bh_executable_file_t;

#if defined(__x86_64__)
#define BH_EXECUTABLE_MACHINE 62U
#elif defined(__aarch64__)
#define BH_EXECUTABLE_MACHINE 183U
#elif defined(__riscv)
#define BH_EXECUTABLE_MACHINE 243U
#else
#define BH_EXECUTABLE_MACHINE 40U
#endif

#define BH_EXECUTABLE_FLAG_EXECUTE 1U
#define BH_EXECUTABLE_FLAG_WRITE 2U
#define BH_EXECUTABLE_FLAG_READ 4U

static inline void bh_executable_file(bh_executable_file_t *out) {
#if defined(__PIC__)
    const uint16_t type = 3U; /* on an MPU build a program has no address of its own */
    const uintptr_t address = 0U;
#else
    const uint16_t type = 2U;
    const uintptr_t address = (uintptr_t)&bh_executable_file & ~(uintptr_t)0xFFFU;
#endif
    *out = (bh_executable_file_t){
        .header = {.ident = {0x7F, 'E', 'L', 'F', sizeof(uintptr_t) == 8U ? 2U : 1U, 1U, 1U},
                   .type = type, .machine = BH_EXECUTABLE_MACHINE, .version = 1U,
                   .entry = address + offsetof(bh_executable_file_t, code),
                   .program_headers = offsetof(bh_executable_file_t, segment),
                   .header_size = sizeof(out->header), .program_header_size = sizeof(out->segment),
                   .program_header_count = 1U},
        .segment = {.type = 1U, .flags = BH_EXECUTABLE_FLAG_READ | BH_EXECUTABLE_FLAG_EXECUTE,
                    .address = address, .physical = address, .file_size = sizeof(*out),
                    .memory_size = sizeof(*out), .alignment = 0x1000U}};
}

static inline long bh_executable_create(uint32_t authority,
                                        const bh_executable_request_t *request, uint32_t *cap) {
    bh_executable_result_t result = {0};
    const long status =
        bh_shared_invoke(authority, BH_BOOTSTRAP_OP_CREATE_EXECUTABLE, request, &result);
    *cap = result.executable_cap;
    return status;
}

static inline long bh_executable_start_as(uint32_t authority, uint32_t image, uint32_t priority,
                                          bh_process_image_result_t *program) {
    const bh_executable_start_t request = {.version = BH_EXECUTABLE_ABI_VERSION,
        .struct_size = sizeof(request), .executable_cap = image,
        .priority = priority, .name = "executable"};
    return bh_shared_invoke(authority, BH_BOOTSTRAP_OP_START_EXECUTABLE, &request, program);
}

static inline long bh_executable_start(uint32_t authority, uint32_t image,
                                       bh_process_image_result_t *program) {
    return bh_executable_start_as(authority, image, BH_PROGRAM_PRIORITY, program);
}

static inline long bh_executable_offer(uint32_t program, uint32_t image, const char *path) {
    bh_executable_offer_t request = {.version = BH_EXECUTABLE_ABI_VERSION,
        .struct_size = sizeof(request), .executable_cap = image};
    for (uint32_t i = 0; path[i] != 0; ++i) request.path[i] = path[i];
    return bh_shared_invoke(program, BH_PROCESS_OP_OFFER_EXECUTABLE, &request, 0);
}

static inline long bh_executable_copied_by(uint32_t program, uint32_t strategy, uint32_t choices) {
    return bh_shared_invoke(program, BH_PROCESS_OP_SET_COPY_STRATEGY,
                            (const void *)(uintptr_t)strategy, (void *)(uintptr_t)choices);
}

static inline bool bh_executable_remove(uint32_t program) {
    (void)bh_shared_invoke(program, BH_PROCESS_OP_TERMINATE, 0, 0);
    for (uint32_t i = 0; i < BH_EXECUTABLE_CHECK_TICKS; ++i) {
        if (bh_shared_invoke(program, BH_PROCESS_OP_REAP, 0, 0) == 0) return true;
        bh_share_sleep();
    }
    return false;
}

static inline int32_t bh_executable_check_refused(uint32_t authority, uint32_t self,
                                                  const bh_executable_request_t *good) {
    uint32_t cap = 0U;
    bh_executable_request_t bad = *good;
    bad.version = 2U;
    if (bh_executable_create(authority, &bad, &cap) != BH_ERR_INVALID_ARGUMENT) return 1;
    bad = *good;
    bad.source = 3U;
    if (bh_executable_create(authority, &bad, &cap) != BH_ERR_INVALID_ARGUMENT) return 2;
    bad = *good;
    bad.kind = 31U;
    if (bh_executable_create(authority, &bad, &cap) != BH_ERR_NOT_SUPPORTED) return 3;
    bad = *good;
    bad.size = 1U << 30;
    if (bh_executable_create(authority, &bad, &cap) != BH_ERR_OVERFLOW) return 4;
    bad = *good;
    bad.size = 0U;
    if (bh_executable_create(authority, &bad, &cap) != BH_ERR_INVALID_ARGUMENT) return 5;
    bad = *good;
    bad.size -= sizeof(uint32_t); /* less than the segment says */
    if (bh_executable_create(authority, &bad, &cap) != BH_ERR_INVALID_ARGUMENT) return 6;
    bad = *good;
    bad.address = 0x10U; /* nothing is there */
    if (bh_executable_create(authority, &bad, &cap) == 0) return 7;
    bad = *good;
    bad.source = BH_EXECUTABLE_FROM_MODULE; /* with an address */
    if (bh_executable_create(authority, &bad, &cap) != BH_ERR_INVALID_ARGUMENT) return 8;
    bad.address = 0U;
    bad.size = 0U; /* no module has this name */
    if (bh_executable_create(authority, &bad, &cap) != BH_ERR_NOT_FOUND) return 9;
    if (bh_executable_create(self, good, &cap) == 0) return 10;

    bh_executable_file_t *file = (bh_executable_file_t *)(uintptr_t)good->address;
    const bh_executable_file_t was = *file;
    file->segment.flags |= BH_EXECUTABLE_FLAG_WRITE;
    if (bh_executable_create(authority, good, &cap) != BH_ERR_INVALID_ARGUMENT) return 11;
    *file = was;
    file->header.machine = 1U;
    if (bh_executable_create(authority, good, &cap) != BH_ERR_INVALID_ARGUMENT) return 12;
    *file = was;
    file->header.ident[0] = 0U;
    if (bh_executable_create(authority, good, &cap) != BH_ERR_INVALID_ARGUMENT) return 13;
    *file = was;
    return cap == 0U ? 0 : 14;
}

/* Starts the image, whose program ends at its first instructions */
static inline int32_t bh_executable_check_runs(uint32_t authority, uint32_t image) {
    bh_process_image_result_t program = {0};
    bh_process_exit_t end = {0};
    if (bh_executable_start(authority, authority, &program) != BH_ERR_INSUFFICIENT_RIGHTS) return 20;
    if (bh_executable_start(authority, image, &program) != 0) return 21;
#if BH_BUDGET_REQUIRED
    bh_process_image_result_t urgent = {0};
    if (bh_executable_start_as(authority, image, BH_PROCESS_PRIORITY_TASK, &urgent) != 0 ||
        bh_shared_invoke(urgent.process_cap, BH_PROCESS_OP_START, 0, 0) != BH_ERR_ACCESS_DENIED ||
        !bh_executable_remove(urgent.process_cap)) return 29;
#endif
    /* More than this program has itself */
    bh_process_image_result_t higher = {0};
    if (bh_executable_start_as(authority, image, BH_PROCESS_PRIORITY_SYSTEM + 1U, &higher) !=
            BH_ERR_INSUFFICIENT_RIGHTS ||
        bh_shared_invoke(program.process_cap, BH_PROCESS_OP_PLACE, (const void *)1,
                         (void *)(uintptr_t)(BH_PROCESS_PRIORITY_SYSTEM + 1U)) !=
            BH_ERR_INSUFFICIENT_RIGHTS) return 40;
    /* Native programs cannot start images */
    if (bh_executable_offer(program.process_cap, image, "/x") != BH_ERR_NOT_SUPPORTED) return 22;
    /* and cannot copy themselves */
    if (bh_executable_copied_by(program.process_cap, BH_COPY_AT_ONCE, 0U) != BH_ERR_NOT_SUPPORTED)
        return 28;
    if (bh_shared_invoke(program.process_cap, BH_PROCESS_OP_START, 0, 0) != 0) return 23;
    if (bh_executable_offer(program.process_cap, image, "/x") != BH_ERR_BAD_STATE) return 24;
    for (uint32_t i = 0; bh_shared_invoke(program.process_cap, BH_PROCESS_OP_QUERY_EXIT, 0, &end) == 0 &&
                         end.reason == BH_PROCESS_RUNS; ++i) {
        if (i == BH_EXECUTABLE_CHECK_TICKS) return 25;
        bh_share_sleep();
    }
    if (end.reason != BH_PROCESS_FAULTED) return 26;
    return bh_executable_remove(program.process_cap) ? 0 : 27;
}

/* module: a program of the boot image. Returns 0, or the step that failed. */
static inline int32_t bh_executable_check(uint32_t authority, uint32_t self, const char *module) {
    bh_executable_file_t file;
    bh_executable_file(&file);
    const bh_executable_request_t from_memory = {.version = BH_EXECUTABLE_ABI_VERSION,
        .struct_size = sizeof(from_memory), .source = BH_EXECUTABLE_FROM_MEMORY,
        .kind = BH_EXECUTABLE_NATIVE, .address = (uintptr_t)&file, .size = sizeof(file),
        .name = "from_memory"};
    int32_t failed = bh_executable_check_refused(authority, self, &from_memory);
    if (failed != 0) return failed;

    bh_executable_request_t from_module = {.version = BH_EXECUTABLE_ABI_VERSION,
        .struct_size = sizeof(from_module), .source = BH_EXECUTABLE_FROM_MODULE,
        .kind = BH_EXECUTABLE_NATIVE};
    for (uint32_t i = 0; module[i] != 0; ++i) from_module.name[i] = module[i];
    for (uint32_t round = 0; round < BH_EXECUTABLE_CHECK_ROUNDS; ++round) {
        uint32_t image = 0U;
        uint32_t other = 0U;
        bh_process_image_result_t program = {0};
        if (bh_executable_create(authority, &from_memory, &image) != 0) return 30;
        /* What the caller does to its memory now changes nothing */
        const uint8_t first = file.header.ident[0];
        file.header.ident[0] = 0U;
        failed = bh_executable_check_runs(authority, image);
        file.header.ident[0] = first;
        if (failed != 0) return failed;

        if (bh_executable_create(authority, &from_module, &other) != 0) return 31;
        if (bh_executable_start(authority, other, &program) != 0) return 32;
        /* Closing the image does nothing to the program */
        if (bh_shared_invoke(other, BH_CAP_OP_CLOSE, 0, 0) != 0) return 33;
        if (bh_shared_invoke(other, BH_CAP_OP_CLOSE, 0, 0) == 0) return 34;
        if (bh_shared_invoke(program.process_cap, BH_PROCESS_OP_QUERY, 0, &program) != 0) return 35;
        if (!bh_executable_remove(program.process_cap)) return 36;
        if (bh_executable_start(authority, other, &program) == 0) return 37;
        if (bh_shared_invoke(image, BH_CAP_OP_CLOSE, 0, 0) != 0) return 38;
    }
    return 0;
}

#endif
