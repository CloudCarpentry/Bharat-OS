#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "mm/aspace.h"
#include "mm/demand_region.h"
#include "mm/fault.h"
#include "mm/user_range.h"
#include "mm/vm_mapping.h"
#include "sched/sched.h"

#define RW (VM_PROT_USER | VM_PROT_READ | VM_PROT_WRITE)

static address_space_t g_space;
static address_space_t *g_current = &g_space;

/* Two touching regions, a gap, a region of the kernel's own, and the last page. */
static vm_region_t g_regions[] = {
    {.base = 0x10000U, .length = 0x2000U, .prot = VM_PROT_USER | VM_PROT_READ},
    {.base = 0x12000U, .length = 0x1000U, .prot = RW},
    {.base = 0x20000U, .length = 0x1000U, .prot = VM_PROT_READ | VM_PROT_WRITE},
    {.base = UINTPTR_MAX - 0xFFFU, .length = 0x1000U, .prot = RW},
};

address_space_t *sched_current_aspace(void) { return g_current; }

static bool g_away;
static kstatus_t g_way_home = K_OK;
static uint32_t g_went_home;

hal_irq_state_t hal_irq_save_disable(void) { return (hal_irq_state_t){0}; }
void hal_irq_restore(hal_irq_state_t state) { (void)state; }
void arch_cpu_relax(void) {}

bool sched_kernel_work_is_away(void) { return g_away; }

kstatus_t sched_begin_kernel_work(void) {
    ++g_went_home;
    if (g_way_home == K_OK) g_away = false;
    return g_way_home;
}

vm_region_t *aspace_lookup_region(address_space_t *aspace, uintptr_t vaddr) {
    assert(aspace == &g_space);
    /* Another CPU than home may read the regions only with the lock */
    assert(!g_away || g_space.lock.locked.value != 0);
    for (size_t i = 0; i < sizeof(g_regions) / sizeof(g_regions[0]); ++i) {
        if (vaddr >= g_regions[i].base && vaddr - g_regions[i].base < g_regions[i].length) {
            return &g_regions[i];
        }
    }
    return NULL;
}

/* No region here has missing pages, see test_demand_region.c */
bool demand_page_is_present(const address_space_t *aspace, uintptr_t page) {
    (void)aspace; (void)page;
    assert(false);
    return false;
}
kstatus_t vm_fill_range(address_space_t *aspace, vm_region_t *region, uintptr_t first,
                        uintptr_t last, uint32_t access) {
    (void)aspace; (void)region; (void)first; (void)last; (void)access;
    assert(false);
    return K_ERR_FAULT;
}

static kstatus_t check(uintptr_t ptr, size_t len, uint32_t access) {
    return mm_user_range_validate_current(ptr, len, access);
}

/* Returns whether the thread had to go home for the answer */
static bool check_away(uintptr_t ptr, size_t len, uint32_t access, kstatus_t expected) {
    g_away = true;
    g_went_home = 0U;
    assert(check(ptr, len, access) == expected);
    return g_went_home != 0U;
}

static void test_away_from_home(void) {
    const uint32_t wr = BH_USER_ACCESS_WRITE;

    assert(!check_away(0x12000U, 0x1000U, wr, K_OK));
    assert(!check_away(0x11FF0U, 0x20U, BH_USER_ACCESS_READ, K_OK));
    assert(g_space.lock.locked.value == 0);

    /* Only home may refuse */
    assert(check_away(0x10000U, 1U, wr, K_ERR_DENIED));
    assert(check_away(0x1000U, 8U, wr, K_ERR_FAULT));

    /* Home changes the regions, so do not look and do not wait */
    spin_lock(&g_space.lock);
    assert(check_away(0x12000U, 8U, wr, K_OK));
    g_way_home = K_ERR_DEV_OFFLINE;
    assert(check_away(0x12000U, 8U, wr, K_ERR_DEV_OFFLINE));
    g_way_home = K_OK;
    spin_unlock(&g_space.lock);

    /* The page must be copied first, which changes the page tables */
    g_regions[1].region_flags = VM_REGION_FLAG_COW;
    assert(check_away(0x12000U, 8U, wr, K_OK));
    g_regions[1].region_flags = 0U;
    g_away = false;
}

int main(void) {
    const uint32_t rd = BH_USER_ACCESS_READ;
    const uint32_t wr = BH_USER_ACCESS_WRITE;

    /* inside one region, across two, and nothing at all */
    assert(check(0x10000U, 0x2000U, rd) == K_OK);
    assert(check(0x11FF0U, 0x20U, rd) == K_OK);
    assert(check(0x10000U, 0x3000U, rd) == K_OK);
    assert(check(0x12000U, 0x1000U, rd | wr) == K_OK);
    assert(check(0x1U, 0U, wr) == K_OK);

    /* every region that the range touches needs the right */
    assert(check(0x10000U, 1U, wr) == K_ERR_DENIED);
    assert(check(0x11FF0U, 0x20U, wr) == K_ERR_DENIED);
    assert(check(0x12000U, 1U, BH_USER_ACCESS_EXEC) == K_ERR_DENIED);

    /* memory that only the kernel can reach */
    assert(check(0x1000U, 8U, rd) == K_ERR_FAULT);
    assert(check(0x12FFFU, 2U, rd) == K_ERR_FAULT);
    assert(check(0x20000U, 8U, rd) == K_ERR_DENIED);

    /* the end of the address space, and past it */
    assert(check(UINTPTR_MAX - 7U, 8U, wr) == K_OK);
    assert(check(UINTPTR_MAX - 7U, 9U, wr) == K_ERR_FAULT);
    assert(check(0x12000U, (size_t)-1, rd) == K_ERR_FAULT);

    test_away_from_home();

    g_current = NULL;
    assert(check(0x10000U, 1U, rd) == K_ERR_DENIED);

    printf("test_user_range passed\n");
    return 0;
}
