/* The start of a Linux program and the system calls that its C library makes on the way to
 * main() and out of it, through the same table that the kernel uses. */
#undef NDEBUG
#include <assert.h>
#include <elf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bh_personality_registry.h"
#include "linux_compat.h"
#include "linux_errno.h"
#include "linux_personality.h"
#include "linux_start.h"
#include "linux_syscall_numbers_x86_64.h"
#include "linux_types.h"
#include "mm/aspace.h"
#include "mm/mem_model.h"
#include "sched/sched.h"
#include "syscall/usercopy.h"
#include "trap/syscall_status.h"
#include "slab.h"
#include "../../mm/aspace_change_stub.h"

#define PAGE 4096U
#define STACK_VA UINT64_C(0x3ffffe000)
#define LOAD_OFFSET UINT64_C(0x40000000)

extern const bh_personality_syscall_table_t bh_linux_syscall_table;
extern void linux_personality_init(void);

static const personality_ops_t *g_ops;
static address_space_t g_space;
static bh_process_t g_process = {.process_id = 0x500000007ULL, .addr_space = &g_space};
static bh_thread_t g_thread = {.thread_id = 0x3100000005ULL, .process = &g_process};
static uint32_t g_allocated;
static bool g_has_random, g_map_fails, g_only_free_range;
static uintptr_t g_map_base;
static char g_console[8192];
static size_t g_console_length;
static uintptr_t g_console_fd;

/* --- The kernel --- */
void bh_personality_registry_register(bh_personality_kind_t kind, const void *ops) {
    assert(kind == BH_PERSONALITY_LINUX);
    g_ops = ops;
}
bool bh_vm_satisfies(const bh_vm_caps_t *required) { (void)required; return true; }
void *kmalloc(size_t size) { ++g_allocated; return malloc(size); }
void kfree(void *memory) { g_allocated -= memory != NULL; free(memory); }
static uint64_t g_now = 1000U;
uint64_t bh_ktime_now(void) { return g_now += 1000U; }
bool arch_random_u64(uint64_t *out) { *out = 0xA5A5A5A5A5A5A5A5ULL; return g_has_random; }
bh_thread_t *sched_current_thread(void) { return &g_thread; }
bh_process_t *sched_current_process(void) { return &g_process; }
void bh_thread_yield(void) {}
void arch_cpu_relax(void) {}
kstatus_t sched_set_thread_pointer(uintptr_t value) { g_thread.thread_pointer = value; return K_OK; }
long bh_syscall_gate(trap_frame_t *frame, const trap_info_t *info) { (void)frame; (void)info; return 0; }
bh_status_t bh_copy_from_user(void *dst, const void *src, size_t n) {
    if (!src) return BH_ERR_FAULT;
    memcpy(dst, src, n);
    return BH_OK;
}
bh_status_t bh_copy_to_user(void *dst, const void *src, size_t n) {
    if (!dst) return BH_ERR_FAULT;
    memcpy(dst, src, n);
    return BH_OK;
}
bh_status_t bh_user_range_validate(const void *p, size_t n, uint32_t a) { (void)p; (void)n; (void)a; return BH_OK; }
kstatus_t bh_status_to_kstatus(bh_status_t status) {
    return status == BH_OK ? K_OK : status == BH_ERR_NOT_SUPPORTED ? K_ERR_UNSUPPORTED : K_ERR_FAULT;
}
kstatus_t vm_find_free_range(address_space_t *space, size_t length, uintptr_t *out) {
    (void)space; (void)length;
    *out = 0x70000000U;
    return K_OK;
}
kstatus_t vm_map_region(address_space_t *space, const vm_map_request_t *request, uintptr_t *out) {
    (void)space;
    if (g_map_fails || (g_only_free_range && request->hint != 0x70000000U)) return K_ERR_VM_ALREADY_MAPPED;
    g_map_base = request->hint;
    *out = request->hint;
    return K_OK;
}
kstatus_t vm_unmap_region(address_space_t *s, uintptr_t a, size_t l) { (void)s; (void)a; (void)l; return K_OK; }
kstatus_t vm_protect_region(address_space_t *s, uintptr_t a, size_t l, uint32_t p) { (void)s; (void)a; (void)l; (void)p; return K_OK; }
bh_operation_result_t bh_sys_read(bh_syscall_ctx_t *ctx) { (void)ctx; return bh_op_result_kstatus(K_ERR_UNSUPPORTED); }
bh_operation_result_t bh_sys_thread_exit(bh_syscall_ctx_t *ctx) { (void)ctx; return bh_op_result_value(0); }
/* As the native call: 4096 bytes at most, to file 1 or 2 */
bh_operation_result_t bh_sys_write(bh_syscall_ctx_t *ctx) {
    g_console_fd = ctx->regs.arg[0];
    if (g_console_fd != 1U && g_console_fd != 2U) return bh_op_result_kstatus(K_ERR_UNSUPPORTED);
    if (ctx->regs.arg[2] > 4096U) return bh_op_result_kstatus(K_ERR_INVALID_ARG);
    if (ctx->regs.arg[1] == 0U) return bh_op_result_kstatus(K_ERR_FAULT);
    memcpy(g_console + g_console_length, (const void *)ctx->regs.arg[1], ctx->regs.arg[2]);
    g_console_length += ctx->regs.arg[2];
    return bh_op_result_value((long)ctx->regs.arg[2]);
}
void sched_sleep(uint64_t ms) { (void)ms; }
kstatus_t user_word_wait(uintptr_t a, uint32_t e, uint32_t b, uint64_t t) { (void)a; (void)e; (void)b; (void)t; return K_ERR_AGAIN; }
uint32_t thread_wake(const bh_process_t *p, thread_wait_kind_t k, uint64_t key, uint32_t b, uint32_t m) {
    (void)p; (void)k; (void)key; (void)b; (void)m;
    return 0U;
}

static long call(uint32_t nr, uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d) {
    assert(nr < bh_linux_syscall_table.entry_count && bh_linux_syscall_table.table[nr].handler);
    bh_syscall_ctx_t ctx = {.thread = &g_thread, .process = &g_process,
                            .personality = BH_PERSONALITY_LINUX};
    ctx.regs.nr = nr;
    ctx.regs.arg[0] = a; ctx.regs.arg[1] = b; ctx.regs.arg[2] = c; ctx.regs.arg[3] = d;
    return g_ops->normalize_syscall_return(bh_linux_syscall_table.table[nr].handler(&ctx));
}

/* --- The start --- */
typedef struct {
    Elf64_Ehdr header;
    Elf64_Phdr program[3];
    uint8_t rest[0x1000];
} image_t;

static image_t *make_image(void) {
    static image_t image;
    memset(&image, 0, sizeof(image));
    memcpy(image.header.e_ident, ELFMAG, SELFMAG);
    image.header.e_ident[EI_CLASS] = ELFCLASS64;
    image.header.e_ident[EI_DATA] = ELFDATA2LSB;
    image.header.e_ident[EI_VERSION] = EV_CURRENT;
    image.header.e_type = ET_DYN;
    image.header.e_machine = EM_X86_64;
    image.header.e_version = EV_CURRENT;
    image.header.e_entry = 0x100;
    image.header.e_phoff = offsetof(image_t, program);
    image.header.e_ehsize = sizeof(Elf64_Ehdr);
    image.header.e_phentsize = sizeof(Elf64_Phdr);
    image.header.e_phnum = 3;
    image.program[0] = (Elf64_Phdr){.p_type = PT_LOAD, .p_flags = PF_R | PF_X, .p_vaddr = 0x2000,
        .p_filesz = 0x800, .p_memsz = 0x800, .p_align = 0x1000};
    image.program[1] = (Elf64_Phdr){.p_type = PT_NOTE};
    image.program[2] = (Elf64_Phdr){.p_type = PT_GNU_STACK};
    return &image;
}

static uint8_t g_page[PAGE] __attribute__((aligned(16)));

static kstatus_t prepare(const image_t *image, const char *name, uintptr_t *sp) {
    const personality_start_t start = {.image = (const uint8_t *)image, .image_size = sizeof(*image),
        .load_offset = LOAD_OFFSET, .entry_point = LOAD_OFFSET + 0x100U, .name = name,
        .stack_page = g_page, .stack_page_va = STACK_VA, .stack_page_size = PAGE};
    return g_ops->prepare_start(&start, sp);
}

static const uint64_t *view(uintptr_t va) {
    assert(va >= STACK_VA && va < STACK_VA + PAGE);
    return (const uint64_t *)(const void *)(g_page + (va - STACK_VA));
}

static uint64_t aux(const uint64_t *vector, uint64_t type) {
    for (; vector[0] != AT_NULL; vector += 2)
        if (vector[0] == type) return vector[1];
    assert(!"entry of the auxiliary vector");
    return 0U;
}

static void test_start(void) {
    uintptr_t sp = 0;
    memset(g_page, 0xEE, sizeof(g_page));
    assert(prepare(make_image(), "hello", &sp) == K_OK);
    assert(sp % 16U == 0U);
    const uint64_t *stack = view(sp);
    assert(stack[0] == 1U && stack[2] == 0U && stack[3] == 0U); /* argc, argv and envp ends */
    assert(strcmp((const char *)view(stack[1]), "hello") == 0);

    const uint64_t *vector = &stack[4];
    /* The headers are in the first segment, which is linked at 0x2000 */
    assert(aux(vector, AT_PHDR) == LOAD_OFFSET + 0x2000U + offsetof(image_t, program));
    assert(aux(vector, AT_PHENT) == sizeof(Elf64_Phdr) && aux(vector, AT_PHNUM) == 3U);
    assert(aux(vector, AT_ENTRY) == LOAD_OFFSET + 0x100U && aux(vector, AT_PAGESZ) == PAGE);
    assert(aux(vector, AT_BASE) == 0U && aux(vector, AT_SECURE) == 0U && aux(vector, AT_UID) == 0U);
    assert(strcmp((const char *)view(aux(vector, AT_EXECFN)), "hello") == 0);

    /* The guard of the C library differs between two starts even without a random unit */
    const uint64_t first[2] = {view(aux(vector, AT_RANDOM))[0], view(aux(vector, AT_RANDOM))[1]};
    assert(first[0] != first[1]);
    assert(prepare(make_image(), "hello", &sp) == K_OK);
    assert(memcmp(first, view(aux(view(sp) + 4, AT_RANDOM)), sizeof(first)) != 0);
    g_has_random = true;
    assert(prepare(make_image(), "hello", &sp) == K_OK);
    assert(view(aux(view(sp) + 4, AT_RANDOM))[0] == 0xA5A5A5A5A5A5A5A5ULL);
    g_has_random = false;

    /* A long name, and none */
    assert(prepare(make_image(), "0123456789012345678901234567890123456789", &sp) == K_OK);
    assert(strlen((const char *)view(view(sp)[1])) == 40U);
    assert(prepare(make_image(), NULL, &sp) == K_OK && *(const char *)view(view(sp)[1]) == 0);
}

#define STACK_PAGES 4U
static uint8_t g_stack[STACK_PAGES][PAGE]; /* the highest page first, as the kernel gives them */

static const void *stack_at(uintptr_t va) {
    const size_t page = (STACK_VA + PAGE - 1U - va) / PAGE;
    assert(va < STACK_VA + PAGE && page < STACK_PAGES);
    return &g_stack[page][va % PAGE];
}
static uint64_t stack_word(uintptr_t va) {
    uint64_t word;
    memcpy(&word, stack_at(va), sizeof(word));
    return word;
}
static void check_string(uintptr_t va, const char *expected) {
    do assert(*(const char *)stack_at(va++) == *expected); while (*expected++ != 0);
}

/* Arguments that need several pages, which are not next to each other in the kernel */
static void test_arguments(void) {
    static char strings[STACK_PAGES * PAGE];
    static char large[2U * PAGE + 1U];
    uint8_t *const pages[STACK_PAGES] = {g_stack[0], g_stack[1], g_stack[2], g_stack[3]};
    memset(large, 'L', sizeof(large) - 1U);
    const char *const list[] = {"command", large, "", "KEY=value", "X="};
    size_t size = 0U;
    for (size_t i = 0; i < 5U; ++i) {
        strcpy(&strings[size], list[i]);
        size += strlen(list[i]) + 1U;
    }
    personality_arguments_t arguments = {.strings = strings, .size = size, .arguments = 3U,
                                         .environment = 2U};
    const image_t *image = make_image();
    personality_start_t start = {.image = (const uint8_t *)image, .image_size = sizeof(*image),
        .load_offset = LOAD_OFFSET, .entry_point = LOAD_OFFSET + 0x100U, .name = "/bin/command",
        .stack_page = g_stack[0], .stack_page_va = STACK_VA, .stack_page_size = PAGE,
        .stack_pages = pages, .stack_page_count = STACK_PAGES, .arguments = &arguments};
    uintptr_t sp = 0U;
    assert(g_ops->prepare_start(&start, &sp) == K_OK && sp % 16U == 0U);
    assert(stack_word(sp) == 3U && stack_word(sp + 32U) == 0U && stack_word(sp + 56U) == 0U);
    for (size_t i = 0; i < 5U; ++i)
        check_string(stack_word(sp + 8U * (i < 3U ? 1U + i : 2U + i)), list[i]);
    uint32_t found = 0U;
    uintptr_t at = sp + 64U;
    for (; stack_word(at) != AT_NULL; at += 16U) {
        if (stack_word(at) != AT_EXECFN) continue;
        check_string(stack_word(at + 8U), "/bin/command");
        ++found;
    }
    assert(found == 1U && at + 16U <= stack_word(sp + 8U)); /* below the strings */

    /* As much as fits, and not one byte more */
    memset(strings, 'z', sizeof(strings));
    size_t fits = 0U;
    for (arguments.arguments = 1U, arguments.environment = 0U, size = PAGE; size <= sizeof(strings);
         ++size) {
        arguments.size = size;
        strings[size - 1U] = 0;
        const kstatus_t status = g_ops->prepare_start(&start, &sp);
        strings[size - 1U] = 'z';
        assert(status == K_OK || status == K_ERR_OVERFLOW);
        assert(status != K_OK || fits == size - PAGE);
        fits += status == K_OK;
    }
    assert(fits > (STACK_PAGES - 2U) * PAGE);
    arguments.size = ~(size_t)0U;
    assert(g_ops->prepare_start(&start, &sp) == K_ERR_OVERFLOW);
    arguments = (personality_arguments_t){.strings = "", .size = 1U, .arguments = UINT32_MAX,
                                          .environment = UINT32_MAX};
    assert(g_ops->prepare_start(&start, &sp) == K_ERR_OVERFLOW);
}

static void test_refused_images(void) {
    uintptr_t sp = 0;
    image_t *image = make_image();
    image->program[1].p_type = PT_INTERP;
    assert(prepare(image, "x", &sp) == K_ERR_UNSUPPORTED);
    image = make_image();
    image->program[0].p_offset = 0x800; /* the headers are not loaded */
    assert(prepare(image, "x", &sp) == K_ERR_UNSUPPORTED);
    image = make_image();
    image->header.e_phnum = 0;
    assert(prepare(image, "x", &sp) != K_OK);
    image = make_image();
    image->header.e_phnum = 60;
    assert(prepare(image, "x", &sp) != K_OK);
    image = make_image();
    image->header.e_phoff = sizeof(*image) - 8U;
    assert(prepare(image, "x", &sp) != K_OK);
    assert(sp == 0U);
}

/* --- System calls --- */
static void test_ids(void) {
    assert(call(LINUX_X86_64_SYS_GETPID, 0, 0, 0, 0) == 7);
    assert(call(LINUX_X86_64_SYS_GETTID, 0, 0, 0, 0) != 7);
    g_process.first_thread_id = g_thread.thread_id = 0x300000005ULL;
    assert(call(LINUX_X86_64_SYS_GETTID, 0, 0, 0, 0) == 7);
    assert(call(LINUX_X86_64_SYS_SET_TID_ADDRESS, 0x1000, 0, 0, 0) == 7);
}

static void test_memory(void) {
    g_process.brk_start = g_process.brk_current = 0x50000000U;
    assert(call(LINUX_X86_64_SYS_BRK, 0, 0, 0, 0) == 0x50000000);
    assert(call(LINUX_X86_64_SYS_BRK, 0x50000d00U, 0, 0, 0) == 0x50000d00 && g_map_base == 0x50000000U);
    g_map_fails = true; /* the old end tells the program that it failed */
    assert(call(LINUX_X86_64_SYS_BRK, 0x50009000U, 0, 0, 0) == 0x50000d00);
    g_map_fails = false;

    const uintptr_t anonymous = 0x22U, fixed = 0x10U;
    assert(call(LINUX_X86_64_SYS_MMAP, 0, 0x5000, 3, anonymous) == 0x70000000);
    g_only_free_range = true; /* the wish is taken */
    assert(call(LINUX_X86_64_SYS_MMAP, 0x60000000U, 0x5000, 3, anonymous) == 0x70000000);
    assert(call(LINUX_X86_64_SYS_MMAP, 0x60000000U, 0x5000, 3, anonymous | fixed) == -LINUX_EEXIST);
    assert(call(LINUX_X86_64_SYS_MMAP, 0, 0x5000, 3, anonymous | fixed) < 0);
    g_only_free_range = false;
    assert(call(LINUX_X86_64_SYS_MMAP, 0x60000000U, 0x5000, 3, anonymous) == 0x60000000);
    assert(call(LINUX_X86_64_SYS_MMAP, 0, 0x5000, 3, 2 /* a file */) == -LINUX_ENOSYS);
}

static void test_output(void) {
    static char large[5000];
    struct { const void *base; size_t length; } parts[3] = {{"ab", 2}, {NULL, 0}, {"cde", 3}};
    memset(large, 'x', sizeof(large));

    assert(call(LINUX_X86_64_SYS_WRITEV, 1, (uintptr_t)parts, 3, 0) == 5);
    assert(g_console_length == 5U && memcmp(g_console, "abcde", 5) == 0);
    assert(call(LINUX_X86_64_SYS_WRITEV, 1, (uintptr_t)parts, (uintptr_t)-1, 0) == -LINUX_EINVAL);
    assert(call(LINUX_X86_64_SYS_WRITEV, 1, 0, 1, 0) == -LINUX_EFAULT);
    assert(call(LINUX_X86_64_SYS_WRITEV, 77, (uintptr_t)parts, 3, 0) == -LINUX_EBADF);

    /* A long text goes out in parts, and so does a vector that contains one */
    g_console_length = 0;
    assert(call(LINUX_X86_64_SYS_WRITE, 2, (uintptr_t)large, sizeof(large), 0) == 4096);
    g_console_length = 0;
    parts[1].base = large; parts[1].length = sizeof(large);
    assert(call(LINUX_X86_64_SYS_WRITEV, 1, (uintptr_t)parts, 3, 0) == 4098 && g_console_length == 4098U);

    /* Another number for the same console */
    g_console_length = 0;
    assert(call(LINUX_X86_64_SYS_DUP2, 1, 9, 0, 0) == 9);
    assert(call(LINUX_X86_64_SYS_WRITE, 9, (uintptr_t)"z", 1, 0) == 1 && g_console_fd == 1U);

    struct { uint64_t words[18]; } stat = {{0}};
    assert(call(LINUX_X86_64_SYS_NEWFSTATAT, 1, (uintptr_t)"", (uintptr_t)&stat, 0x1000) == 0);
    assert((((const uint32_t *)&stat)[6] & 0170000U) == 0020000U); /* a character device */
    assert(call(LINUX_X86_64_SYS_NEWFSTATAT, 1, (uintptr_t)"", (uintptr_t)&stat, 0) == -LINUX_ENOENT);
}

/* What the layer cannot do has to fail, or a program builds on it */
static void test_honest_failures(void) {
    uint64_t random[2] = {0};
    const uintptr_t to = (uintptr_t)random;
    assert(call(LINUX_X86_64_SYS_GETRANDOM, to, 16, 1, 0) == -LINUX_EAGAIN);
    assert(call(LINUX_X86_64_SYS_GETRANDOM, to, 16, 0, 0) == -LINUX_ENOSYS && random[0] == 0U);
    const long file = call(LINUX_X86_64_SYS_OPEN, (uintptr_t)"/dev/urandom", 0, 0, 0);
    assert(file >= 3 && call(LINUX_X86_64_SYS_READ, (uintptr_t)file, to, 16, 0) < 0);
    g_has_random = true;
    assert(call(LINUX_X86_64_SYS_GETRANDOM, to, 12, 0, 0) == 12);
    assert(random[0] == 0xA5A5A5A5A5A5A5A5ULL && random[1] == 0xA5A5A5A5U);
    assert(call(LINUX_X86_64_SYS_READ, (uintptr_t)file, to, 16, 0) == 16);
    g_has_random = false;

    assert(call(LINUX_X86_64_SYS_EXECVE, (uintptr_t)"/bin/sh", 0, 0, 0) == -LINUX_ENOENT);
    assert(call(LINUX_X86_64_SYS_ARCH_PRCTL, 0x1001 /* ARCH_SET_GS */, 0x1000, 0, 0) == -LINUX_EINVAL);
    assert(call(LINUX_X86_64_SYS_ARCH_PRCTL, 0x1002 /* ARCH_SET_FS */, 0x1000, 0, 0) == 0);
    assert(g_ops->normalize_syscall_return(bh_op_result_kstatus(K_ERR_INVALID_SYSCALL)) == -LINUX_ENOSYS);
}

static void test_stat(void) {
    struct { uint32_t mask, blksize; uint8_t rest[248]; } file; /* struct statx of Linux */
    memset(&file, 0, sizeof(file));
    const long at_empty_path = 0x1000;
    bh_syscall_ctx_t ctx = {.thread = &g_thread, .process = &g_process,
                            .personality = BH_PERSONALITY_LINUX};
    const bh_syscall_meta_t *statx = &bh_linux_syscall_table.table[LINUX_X86_64_SYS_STATX];
    ctx.regs.arg[0] = 1U;
    ctx.regs.arg[1] = (uintptr_t)"";
    ctx.regs.arg[2] = (uintptr_t)at_empty_path;
    ctx.regs.arg[4] = (uintptr_t)&file;
    assert(g_ops->normalize_syscall_return(statx->handler(&ctx)) == 0);
    assert((file.mask & 0x7FFU) == 0x7FFU && file.blksize != 0U);
    uint16_t mode;
    memcpy(&mode, (const uint8_t *)&file + 28, sizeof(mode));
    assert((mode & 0170000) == 0020000); /* the console is a character device */
    ctx.regs.arg[0] = 99U;
    assert(g_ops->normalize_syscall_return(statx->handler(&ctx)) == -LINUX_EBADF);
    ctx.regs.arg[0] = 1U;
    ctx.regs.arg[4] = 0U;
    assert(g_ops->normalize_syscall_return(statx->handler(&ctx)) == -LINUX_EFAULT);
}

/* How long a call waits, in ms */
static uint64_t waited(uint32_t nr, uintptr_t files, uintptr_t count, uintptr_t timeout) {
    const uint64_t start = g_now;
    assert(call(nr, files, count, timeout, 0) == 0);
    return (g_now - start) / 1000000U;
}

static void test_poll_waits(void) {
    const long event = call(LINUX_X86_64_SYS_EVENTFD2, 0, 0, 0, 0);
    assert(event >= 3);
    struct { int fd; short events, revents; } none = {.fd = (int)event, .events = 1 /* POLLIN */};
    const uintptr_t file = (uintptr_t)&none;
    linux_timespec_t time = {.tv_nsec = 20000000};
    assert(waited(LINUX_X86_64_SYS_POLL, file, 1, 0) == 0U);
    assert(waited(LINUX_X86_64_SYS_POLL, file, 1, 20) == 20U);
    assert(waited(LINUX_X86_64_SYS_PPOLL, file, 1, (uintptr_t)&time) == 20U);
    /* Without files it is a way to sleep */
    assert(waited(LINUX_X86_64_SYS_POLL, 0, 0, 20) == 20U);
    assert(waited(LINUX_X86_64_SYS_PPOLL, 0, 0, (uintptr_t)&time) == 20U);
    time.tv_nsec = 1000000000;
    assert(call(LINUX_X86_64_SYS_PPOLL, file, 1, (uintptr_t)&time, 0) == -LINUX_EINVAL);
    assert(call(LINUX_X86_64_SYS_CLOSE, (uintptr_t)event, 0, 0, 0) == 0);
}

/* The kernel refuses to copy the memory of a program in a fast call, so one that does always
 * fails. */
static void test_fast_calls(void) {
    for (uint32_t nr = 0; nr < bh_linux_syscall_table.entry_count; ++nr) {
        const uint32_t flags = bh_linux_syscall_table.table[nr].flags;
        assert((flags & BH_SYSCALL_F_FAST) == 0U ||
               (flags & (BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE | BH_SYSCALL_F_BLOCKING)) == 0U);
    }
}

/* Away from the program's home CPU, a call may use the thread, the clock and memory only */
static void test_calls_on_any_cpu(void) {
    static const uint32_t anywhere[] = {
        LINUX_X86_64_SYS_FUTEX, LINUX_X86_64_SYS_SCHED_YIELD, LINUX_X86_64_SYS_NANOSLEEP,
        LINUX_X86_64_SYS_CLOCK_NANOSLEEP, LINUX_X86_64_SYS_CLOCK_GETTIME,
        LINUX_X86_64_SYS_GETPID, LINUX_X86_64_SYS_GETTID, LINUX_X86_64_SYS_RT_SIGPROCMASK,
        LINUX_X86_64_SYS_RT_SIGRETURN, LINUX_X86_64_SYS_MADVISE /* goes home if needed */};
    for (uint32_t nr = 0; nr < bh_linux_syscall_table.entry_count; ++nr) {
        if (!bh_linux_syscall_table.table[nr].handler) continue;
        bool listed = false;
        for (size_t i = 0; i < sizeof(anywhere) / sizeof(anywhere[0]); ++i)
            listed = listed || anywhere[i] == nr;
        assert(bh_linux_syscall_table.runs_on_any_cpu(nr) == listed);
    }
}

static void test_end(void) {
    int ends[2];
    assert(g_process.personality_data && g_allocated == 1U);
    /* More pipes than there are, if any program left its own behind */
    for (int round = 0; round < 200; ++round) {
        assert(call(LINUX_X86_64_SYS_PIPE2, (uintptr_t)ends, 0, 0, 0) == 0);
        g_ops->process_ended(&g_process);
        assert(g_allocated == 0U && !g_process.personality_data);
        g_ops->process_ended(&g_process); /* the end is tried again if a CPU did not answer */
    }
    /* Nothing of the last program is left for the next one */
    assert(call(LINUX_X86_64_SYS_CLOSE, 9, 0, 0, 0) == -LINUX_EBADF);
    g_ops->process_ended(&g_process);
}

int main(void) {
    linux_personality_init();
    assert(g_ops && g_ops->prepare_start && g_ops->process_ended);
    test_start();
    test_arguments();
    test_refused_images();
    test_ids();
    test_memory();
    test_output();
    test_honest_failures();
    test_stat();
    test_poll_waits();
    test_fast_calls();
    test_calls_on_any_cpu();
    test_end();
    printf("test_linux_start passed\n");
    return 0;
}
