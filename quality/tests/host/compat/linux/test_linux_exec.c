/* execve() of the Linux layer: which programs it finds, how it copies the arguments, what is
 * inherited by a copy, and that nothing changes if any step fails. */
#undef NDEBUG
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "capability.h"
#include "linux_schedule.h"
#include "linux_errno.h"
#include "linux_exec.h"
#include "linux_thread.h"
#include "mm.h"
#include "mm/mem_account.h"
#include "process/executable_image.h"
#include "process/process_limits.h"
#include "process/process_replace.h"
#include "syscall/usercopy.h"

#define MEMORY_BYTES (16U * PAGE_SIZE)
#define CAPS 8U

/* The memory of the program. Every address outside is refused. */
static uint8_t g_memory[MEMORY_BYTES] __attribute__((aligned(PAGE_SIZE)));
static uint32_t g_allocated, g_allocations_left;
static linux_process_state_t g_state;
static mem_account_t g_account;
static bh_process_t g_process = {.personality_data = &g_state, .account = &g_account};
static bh_process_t g_copy;
static bh_thread_t g_thread = {.process = &g_process};
static bh_thread_t g_next;
static jmp_buf g_new_program;

/* cap n stands for image n */
static bool g_cap_ends[CAPS]; /* the launcher took it back */
static executable_image_t g_images[CAPS];
static kstatus_t g_inherit_status, g_replace_status;
static uint32_t g_closed;
static struct {
    uint32_t image, arguments, environment;
    char name[64];
    char strings[256];
} g_started;

/* --- The kernel --- */
void *kmalloc(size_t size) {
    if (g_allocations_left == 0U) return NULL;
    --g_allocations_left;
    ++g_allocated;
    return malloc(size);
}
void kfree(void *memory) {
    g_allocated -= memory != NULL;
    free(memory);
}
bh_status_t bh_copy_from_user(void *to, const void *from, size_t size) {
    const uintptr_t start = (uintptr_t)g_memory;
    const uintptr_t at = (uintptr_t)from;
    assert(size <= PAGE_SIZE);
    if (at < start || at > start + MEMORY_BYTES || size > start + MEMORY_BYTES - at)
        return BH_ERR_FAULT;
    memcpy(to, from, size);
    return BH_OK;
}
linux_process_state_t *linux_get_or_create_process_state(struct bh_process *process) {
    return process->personality_data;
}
void linux_close_files_for_exec(linux_process_state_t *state) {
    assert(state == &g_state);
    ++g_closed;
}
int cap_table_lookup(const capability_table_t *table, uint32_t cap, cap_type_t type,
                     cap_rights_mask_t rights, capability_entry_t *out) {
    (void)table;
    assert(type == CAP_TYPE_EXECUTABLE && rights == CAP_RIGHT_EXECUTE && cap < CAPS);
    if (g_cap_ends[cap]) return -1;
    out->object_ref = (uintptr_t)&g_images[cap];
    return 0;
}
kstatus_t cap_table_inherit(const capability_table_t *from, uint32_t cap, capability_table_t *to,
                            cap_rights_mask_t rights, uint32_t *out) {
    (void)from; (void)to;
    assert(rights == CAP_RIGHT_EXECUTE);
    if (g_inherit_status != K_OK) return g_inherit_status;
    if (g_cap_ends[cap]) return K_ERR_CAP_STALE;
    *out = cap + 100U;
    return K_OK;
}
void executable_image_acquire(uint64_t image) { ++((executable_image_t *)(uintptr_t)image)->references; }
void executable_image_release(uint64_t image) { --((executable_image_t *)(uintptr_t)image)->references; }
void sched_finish_kernel_work_first(void) {}

kstatus_t process_replace_prepare(const bh_user_image_t *image, process_replacement_t *out) {
    const executable_image_t *of = NULL;
    for (uint32_t i = 0; i < CAPS; ++i) if (g_images[i].bytes == image->bytes) of = &g_images[i];
    /* It may be taken back while the program is loaded */
    assert(of && of->references == 1U && of->size == image->size);
    assert(g_closed == 0U); /* or a failure would have lost files */
    if (g_replace_status != K_OK) return g_replace_status;
    g_started.image = (uint32_t)(of - g_images);
    g_started.arguments = image->arguments->arguments;
    g_started.environment = image->arguments->environment;
    snprintf(g_started.name, sizeof(g_started.name), "%s", image->name);
    if (image->arguments->size <= sizeof(g_started.strings))
        memcpy(g_started.strings, image->arguments->strings, image->arguments->size);
    *out = (process_replacement_t){.thread_id = 9U};
    return K_OK;
}
bh_thread_t *process_replace_thread(const process_replacement_t *next) {
    assert(next->thread_id == 9U);
    return &g_next;
}
/* --- linux_signal.c --- */
static uint32_t g_signals_reset;
void linux_schedule_new_thread(bh_thread_t *thread) { assert(thread); }
void linux_signals_for_exec(linux_signals_t *signals) {
    assert(signals == &g_state.signals);
    ++g_signals_reset;
}
void linux_signals_replace_thread(bh_thread_t *thread) {
    assert(thread == &g_next && g_signals_reset != 0U);
    thread->personality_data[LINUX_THREAD_SIGNAL_MASK] =
        g_thread.personality_data[LINUX_THREAD_SIGNAL_MASK];
}
void process_replace_finish(process_replacement_t *next) {
    (void)next;
    longjmp(g_new_program, 1);
}

/* --- The tests --- */
static char *put(size_t at, const char *text) { return strcpy((char *)&g_memory[at], text); }

static uintptr_t *list(size_t at, uintptr_t first, uintptr_t second) {
    uintptr_t *words = (uintptr_t *)(void *)&g_memory[at];
    words[0] = first;
    words[1] = second;
    words[2] = 0U;
    return words;
}

/* 1 if the new program started */
static long execve_of(const void *path, const void *argv, const void *envp) {
    bh_syscall_ctx_t ctx = {.thread = &g_thread, .process = &g_process};
    ctx.regs.arg[0] = (uintptr_t)path;
    ctx.regs.arg[1] = (uintptr_t)argv;
    ctx.regs.arg[2] = (uintptr_t)envp;
    const uint32_t allocated = g_allocated;
    g_closed = 0U;
    long result = 1;
    if (setjmp(g_new_program) == 0) result = (long)linux_sys_execve(&ctx).value;
    /* Whether it worked or not, only what the program had before is left */
    assert(g_allocated == allocated && g_account.used == 0U);
    assert(g_closed == (result == 1 ? 1U : 0U));
    for (uint32_t i = 0; i < CAPS; ++i) assert(g_images[i].references == 0U);
    return result;
}

static void test_paths(void) {
    static const struct { const char *cwd, *path, *result; } cases[] = {
        {"/", "/bin/a", "/bin/a"},      {"/", "bin/a", "/bin/a"},   {"/usr", "a", "/usr/a"},
        {"/usr/lib", "../a", "/usr/a"}, {"/usr", "../../../a", "/a"}, {"/usr", "/bin//./a/", "/bin/a"},
        {"/usr", "/", "/"},             {"/usr", "..", "/"},        {"/", ".hidden/..a", "/.hidden/..a"},
        {"/", "/a/../../b", "/b"}};
    char out[32];
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        assert(linux_absolute_path(cases[i].cwd, cases[i].path, out, sizeof(out)));
        assert(strcmp(out, cases[i].result) == 0);
    }
    assert(linux_absolute_path("/", "/23", out, 4U) && !linux_absolute_path("/", "/234", out, 4U));
    assert(linux_absolute_path("/", "/", out, 2U));
}

static void test_offers(void) {
    char path[32];
    assert(linux_offer_executable(&g_process, "bin/a", 1U) == K_ERR_INVALID_ARG);
    assert(linux_offer_executable(&g_process, "/bin/../a", 1U) == K_ERR_INVALID_ARG);
    g_allocations_left = 0U;
    assert(linux_offer_executable(&g_process, "/bin/a", 1U) == K_ERR_NO_MEMORY);
    g_allocations_left = UINT32_MAX;
    assert(g_state.offers == NULL);
    assert(linux_offer_executable(&g_process, "/bin/a", 1U) == K_OK);
    assert(linux_offer_executable(&g_process, "/bin/b", 2U) == K_OK);
    assert(linux_offer_executable(&g_process, "/bin/a", 3U) == K_ERR_BAD_STATE);
    for (uint32_t i = 2U; i < PROCESS_MAX_EXECUTABLES; ++i) {
        snprintf(path, sizeof(path), "/more/%u", i);
        assert(linux_offer_executable(&g_process, path, 3U) == K_OK);
    }
    assert(linux_offer_executable(&g_process, "/one-more", 3U) == K_ERR_NO_RESOURCES);
    assert(g_allocated == 1U);
}

static void test_start(void) {
    /* A string that ends with the last byte of the memory: nothing behind it may be read */
    char *path = put(MEMORY_BYTES - sizeof("b"), "b");
    strcpy(g_state.cwd, "/bin");
    const uintptr_t *argv = list(0, (uintptr_t)put(100, "first"), (uintptr_t)put(PAGE_SIZE - 3U, "second"));
    const uintptr_t *envp = list(200, (uintptr_t)put(300, "KEY=1"), 0U);
    g_thread.personality_data[LINUX_THREAD_SIGNAL_MASK] = 0xF0U;
    assert(execve_of(path, argv, envp) == 1);
    assert(g_started.image == 2U && strcmp(g_started.name, "/bin/b") == 0);
    assert(g_started.arguments == 2U && g_started.environment == 1U);
    assert(memcmp(g_started.strings, "first\0second\0KEY=1", 19U) == 0);
    assert(g_next.personality_data[LINUX_THREAD_SIGNAL_MASK] == 0xF0U);

    /* No list at all. A program may look at its first argument without a check. */
    assert(execve_of(path, NULL, NULL) == 1);
    assert(g_started.arguments == 1U && g_started.environment == 0U && g_started.strings[0] == 0);
}

static void test_failures(void) {
    const char *path = put(400, "/bin/a");
    const uintptr_t *argv = list(0, (uintptr_t)put(100, "x"), 0U);
    assert(execve_of(put(500, "/bin/c"), argv, NULL) == -LINUX_ENOENT);
    assert(execve_of(put(500, ""), argv, NULL) == -LINUX_ENOENT);
    assert(execve_of(NULL, argv, NULL) == -LINUX_EFAULT);
    assert(execve_of(path, (void *)8, NULL) == -LINUX_EFAULT);
    assert(execve_of(path, list(0, 8U, 0U), NULL) == -LINUX_EFAULT);
    assert(execve_of(path, argv, (void *)8) == -LINUX_EFAULT);
    argv = list(0, (uintptr_t)put(100, "x"), 0U);

    char *large = (char *)&g_memory[PAGE_SIZE];
    memset(large, 'l', 10U * PAGE_SIZE);
    large[10U * PAGE_SIZE] = 0;
    assert(execve_of(large, argv, NULL) == -LINUX_ENAMETOOLONG);
    assert(execve_of(path, list(0, (uintptr_t)large, 0U), NULL) == -LINUX_E2BIG);
    /* Many small ones: a list without an end */
    uintptr_t *words = (uintptr_t *)(void *)large;
    for (size_t i = 0; i < 10U * PAGE_SIZE / sizeof(*words); ++i) words[i] = (uintptr_t)path;
    assert(execve_of(path, words, NULL) == -LINUX_E2BIG);

    argv = list(0, (uintptr_t)put(100, "x"), 0U);
    g_cap_ends[1] = true;
    assert(execve_of(path, argv, NULL) == -LINUX_EACCES);
    g_cap_ends[1] = false;
    g_allocations_left = 0U;
    assert(execve_of(path, argv, NULL) == -LINUX_ENOMEM);
    g_allocations_left = UINT32_MAX;
    g_account.limit = 100U;
    assert(execve_of(path, argv, NULL) == -LINUX_ENOMEM);
    g_account.limit = ~(size_t)0U;

    static const struct { kstatus_t status; long error; } cases[] = {
        {K_ERR_NO_MEMORY, LINUX_ENOMEM}, {K_ERR_QUOTA_EXCEEDED, LINUX_ENOMEM},
        {K_ERR_UNSUPPORTED, LINUX_ENOEXEC}, {K_ERR_OVERFLOW, LINUX_E2BIG},
        {K_ERR_BUSY, LINUX_EAGAIN}, {K_ERR_INTERRUPTED, LINUX_EINTR}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        g_replace_status = cases[i].status;
        assert(execve_of(path, argv, NULL) == -cases[i].error);
    }
    g_replace_status = K_OK;
    assert(execve_of(path, argv, NULL) == 1 && g_started.image == 1U);
}

static void test_copies(void) {
    linux_process_state_t copy = {0};
    g_cap_ends[1] = true;
    assert(linux_copy_offers(&g_process, &copy, &g_copy) == K_OK);
    /* Its own capabilities, and none for what was taken back */
    g_copy.personality_data = &copy;
    assert(linux_offer_executable(&g_copy, "/bin/b", 3U) == K_ERR_BAD_STATE);
    assert(linux_offer_executable(&g_copy, "/bin/a", 3U) == K_OK);
    kfree(copy.offers);
    g_cap_ends[1] = false;

    copy = (linux_process_state_t){0};
    g_inherit_status = K_ERR_NO_RESOURCES;
    assert(linux_copy_offers(&g_process, &copy, &g_copy) == K_ERR_NO_RESOURCES);
    kfree(copy.offers); /* with the state, as when the copy is given up */
    g_inherit_status = K_OK;
    copy = (linux_process_state_t){0};
    g_allocations_left = 0U;
    assert(linux_copy_offers(&g_process, &copy, &g_copy) == K_ERR_NO_MEMORY && !copy.offers);
    g_allocations_left = UINT32_MAX;
    assert(g_allocated == 1U);

    /* A program without any */
    linux_process_state_t none = {0};
    g_copy.personality_data = &none;
    assert(linux_copy_offers(&g_copy, &copy, &g_process) == K_OK && !copy.offers);
}

int main(void) {
    g_account.limit = ~(size_t)0U;
    g_allocations_left = UINT32_MAX;
    for (uint32_t i = 0; i < CAPS; ++i)
        g_images[i] = (executable_image_t){.bytes = (const uint8_t *)&g_images[i], .size = 10U + i};
    test_paths();
    test_offers();
    test_start();
    test_failures();
    test_copies();
    kfree(g_state.offers);
    assert(g_allocated == 0U);
    printf("test_linux_exec passed\n");
    return 0;
}
