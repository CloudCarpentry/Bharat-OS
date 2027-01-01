/* How a Linux program is copied: what its launcher decides, and what it may choose itself */
#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include <bharat/uapi/bootstrap/service_launch.h>

#include "linux_copy.h"
#include "linux_errno.h"
#include "linux_family.h"
#include "linux_procfs.h"
#include "mm/mem_account.h"
#include "syscall/usercopy.h"

#define COPY_FILE "/proc/bharat/copy"
#define ALL (BH_COPY_MAY(BH_COPY_AUTOMATIC) | BH_COPY_MAY(BH_COPY_SHARED) | BH_COPY_MAY(BH_COPY_AT_ONCE))

static linux_process_state_t g_state;
static address_space_t g_space;
static bh_process_t g_program = {.addr_space = &g_space};
static bool g_no_memory, g_can_copy, g_can_share, g_bad_buffer;
static kstatus_t g_chosen_status;
static uint32_t g_set, g_clear, g_chosen, g_went_home;
static kstatus_t g_home_status;

linux_process_state_t *linux_get_or_create_process_state(struct bh_process *process) {
    if (!g_no_memory) process->personality_data = &g_state;
    return process->personality_data;
}
bool demand_can_copy(const address_space_t *aspace, demand_copy_t how) {
    assert(aspace == &g_space);
    return g_can_copy && (how == DEMAND_COPY_NOW || g_can_share);
}
kstatus_t vm_choose_copied(address_space_t *aspace, uintptr_t address, size_t length, uint32_t set,
                           uint32_t clear) {
    assert(aspace == &g_space && address == 0x5000U && length == 0x1800U && g_went_home == g_chosen + 1U);
    g_set = set;
    g_clear = clear;
    ++g_chosen;
    return g_chosen_status;
}
kstatus_t sched_begin_kernel_work(void) {
    ++g_went_home;
    return g_home_status;
}
bool linux_object_claim(int *in_use) { return *in_use ? false : (*in_use = 1, true); }
void linux_object_release(int *in_use) { *in_use = 0; }
uint64_t sched_usage_time_us(const sched_usage_t *usage) { return (uint64_t)usage->time_ms * 1000U; }
void linux_family_usage(const bh_process_t *process, sched_usage_t *out) { (void)process; (void)out; }
bh_status_t bh_copy_from_user(void *to, const void *from, size_t size) {
    if (g_bad_buffer) return BH_ERR_FAULT;
    memcpy(to, from, size);
    return BH_OK;
}
bh_status_t bh_copy_to_user(void *to, const void *from, size_t size) {
    memcpy(to, from, size);
    return BH_OK;
}

static void reset(void) {
    memset(&g_state, 0, sizeof(g_state));
    g_program.personality_data = NULL;
    g_no_memory = g_bad_buffer = false;
    g_can_copy = g_can_share = true;
}

/* As two programs that open, use and close the file */
static bool file_says(const char *expected) {
    linux_procfs_file_t *file = linux_procfs_generate(COPY_FILE, &g_program);
    char text[32] = {0};
    uint64_t offset = 0U;
    assert(file && linux_procfs_read(file, &offset, text, sizeof(text) - 1U) >= 0);
    linux_procfs_file_unref(file);
    return strcmp(text, expected) == 0;
}
static long file_takes(const char *text) {
    linux_procfs_file_t *file = linux_procfs_generate(COPY_FILE, &g_program);
    assert(file);
    const long result = linux_procfs_write(file, &g_program, text, strlen(text));
    linux_procfs_file_unref(file);
    return result;
}

static void test_launcher_decides(void) {
    reset();
    assert(file_says("auto\n") && linux_copy_way(&g_state) == DEMAND_COPY_ON_WRITE);
    assert(file_takes("at-once") == -LINUX_EPERM && file_takes("auto") == -LINUX_EPERM);
    assert(linux_set_copy_strategy(&g_program, BH_COPY_AT_ONCE, 0U) == K_OK);
    assert(file_says("at-once\n") && linux_copy_way(&g_state) == DEMAND_COPY_NOW);
    assert(file_takes("shared") == -LINUX_EPERM && file_says("at-once\n"));

    /* Nothing changes if it cannot be done */
    g_can_share = false;
    assert(linux_set_copy_strategy(&g_program, BH_COPY_SHARED, 0U) == K_ERR_UNSUPPORTED);
    assert(linux_set_copy_strategy(&g_program, BH_COPY_AUTOMATIC, BH_COPY_MAY(BH_COPY_SHARED)) ==
           K_ERR_UNSUPPORTED);
    assert(file_says("at-once\n") && g_state.copy_choices == 0U);
    assert(linux_set_copy_strategy(&g_program, BH_COPY_AUTOMATIC, 0U) == K_OK);
    g_can_copy = false; /* an MPU */
    assert(linux_set_copy_strategy(&g_program, BH_COPY_AUTOMATIC, 0U) == K_ERR_UNSUPPORTED);
    assert(linux_set_copy_strategy(&g_program, BH_COPY_AT_ONCE, 0U) == K_ERR_UNSUPPORTED);

    reset();
    g_no_memory = true;
    assert(linux_set_copy_strategy(&g_program, BH_COPY_AT_ONCE, 0U) == K_ERR_NO_MEMORY);
}

static void test_program_chooses(void) {
    reset();
    assert(linux_set_copy_strategy(&g_program, BH_COPY_AUTOMATIC, ALL) == K_OK);
    assert(file_takes("at-once") == 7 && linux_copy_way(&g_state) == DEMAND_COPY_NOW);
    assert(file_takes("shared\n") == 7 && linux_copy_way(&g_state) == DEMAND_COPY_ON_WRITE);
    assert(file_says("shared\n"));

    static const char *const wrong[] = {"", "\n", "share", "shared\n\n", "shared x", "Auto",
                                        "at-once, and much more than that"};
    for (uint32_t i = 0U; i < sizeof(wrong) / sizeof(wrong[0]); ++i)
        assert(file_takes(wrong[i]) == -LINUX_EINVAL && file_says("shared\n"));
    g_bad_buffer = true;
    assert(file_takes("auto") == -LINUX_EFAULT);
    g_bad_buffer = false;

    assert(linux_set_copy_strategy(&g_program, BH_COPY_SHARED, BH_COPY_MAY(BH_COPY_AT_ONCE)) == K_OK);
    assert(file_takes("auto") == -LINUX_EPERM && file_takes("at-once") == 7);
    assert(file_takes("shared") == -LINUX_EPERM); /* not even back */

    linux_procfs_file_t *other = linux_procfs_generate("/proc/version", &g_program);
    assert(other && linux_procfs_write(other, &g_program, "auto", 4U) == -LINUX_EROFS);
    linux_procfs_file_unref(other);
}

static long advise(uintptr_t address, size_t length, int advice) {
    bh_syscall_ctx_t ctx = {.process = &g_program};
    ctx.regs.arg[0] = address;
    ctx.regs.arg[1] = length;
    ctx.regs.arg[2] = (uintptr_t)advice;
    return (long)linux_sys_madvise(&ctx).value;
}

static void test_areas(void) {
    static const struct { int advice; uint32_t set, clear; } known[] = {
        {10, VM_REGION_FLAG_NOT_COPIED, 0U}, {11, 0U, VM_REGION_FLAG_NOT_COPIED},
        {18, VM_REGION_FLAG_COPIED_EMPTY, 0U}, {19, 0U, VM_REGION_FLAG_COPIED_EMPTY}};
    reset();
    for (uint32_t i = 0U; i < 4U; ++i)
        assert(advise(0x5000U, 0x1800U, known[i].advice) == 0 && g_set == known[i].set &&
               g_clear == known[i].clear);
    static const struct { kstatus_t status; long error; } cases[] = {
        {K_ERR_NOT_FOUND, -LINUX_ENOMEM}, {K_ERR_NO_MEMORY, -LINUX_ENOMEM},
        {K_ERR_INVALID_ARG, -LINUX_EINVAL}, {K_ERR_QUOTA_EXCEEDED, -LINUX_ENOMEM}};
    for (uint32_t i = 0U; i < 4U; ++i) {
        g_chosen_status = cases[i].status;
        assert(advise(0x5000U, 0x1800U, 10) == cases[i].error);
    }
    g_chosen_status = K_OK;
    g_home_status = K_ERR_TIMEOUT;
    assert(advise(0x5000U, 0x1800U, 10) == -LINUX_EAGAIN);
    g_home_status = K_OK;
    g_chosen = g_went_home = 0U;
    assert(advise(0x5000U, 0x1800U, 4) == -LINUX_EINVAL); /* MADV_DONTNEED would have to do something */
    assert(advise(0x5000U, 0U, 4) == -LINUX_EINVAL && advise(0x5000U, 0U, 10) == 0);
    assert(advise(0x5001U, 0x1000U, 10) == -LINUX_EINVAL && g_chosen == 0U);
    assert(g_went_home == 0U); /* a refusal takes no other CPU */
}

int main(void) {
    test_launcher_decides();
    test_program_chooses();
    test_areas();
    return 0;
}
