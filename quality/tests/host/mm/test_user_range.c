#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "mm/aspace.h"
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

vm_region_t *aspace_lookup_region(address_space_t *aspace, uintptr_t vaddr) {
    assert(aspace == &g_space);
    for (size_t i = 0; i < sizeof(g_regions) / sizeof(g_regions[0]); ++i) {
        if (vaddr >= g_regions[i].base && vaddr - g_regions[i].base < g_regions[i].length) {
            return &g_regions[i];
        }
    }
    return NULL;
}

static kstatus_t check(uintptr_t ptr, size_t len, uint32_t access) {
    return mm_user_range_validate_current(ptr, len, access);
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

    g_current = NULL;
    assert(check(0x10000U, 1U, rd) == K_ERR_DENIED);

    printf("test_user_range passed\n");
    return 0;
}
