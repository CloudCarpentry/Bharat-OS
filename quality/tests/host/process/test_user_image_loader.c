#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../sched/long_work_stub.h"
#include "bharat_config.h"
#undef BHARAT_MPU_USER_SIZE
#define BHARAT_MPU_USER_SIZE (512U * 1024U)

/* Built twice: with page tables and with BHARAT_PROFILE_MPU_ONLY, where a program runs in the
 * RAM of the same address. The loader is included, so that the size above counts. */
#include "../../../../core/kernel/src/process/user_image_loader.c"

#define CODE_FILE 5000U
#define CODE_AT 0x1234U /* in the image, not page aligned */
#define DATA_FILE 100U
#define DATA_MEMORY 9000U /* the rest is zero and reaches into two more pages */
#define DATA_AT 0x4010U
#define FILE_SIZE (4U * PAGE_SIZE)

/* ---- Every step that can fail counts down, and fails at 0 ---- */

static uint32_t g_steps_left;

static bool step_fails(void) {
    return g_steps_left != 0U && --g_steps_left == 0U;
}

/* ---- Memory: a page or block that nobody wrote holds what the last user left ---- */

#define PAGES 64U
#define DIRTY 0xEEU

static uint8_t g_memory[BHARAT_MPU_USER_SIZE] __attribute__((aligned(BHARAT_MPU_USER_SIZE)));
static uint32_t g_pages_in_use;
static mem_account_t g_account;

typedef struct { uintptr_t va; uintptr_t pa; size_t size; uint32_t prot; } mapping_t;
static mapping_t g_mappings[PAGES];
#define REGIONS 8U
static vm_region_t g_regions[REGIONS];
static address_space_t g_aspace;
static uint32_t g_caps;
static uint32_t g_published;
static size_t g_written_back;

#if defined(BHARAT_PROFILE_MPU_ONLY)
#define GRANULE 0x4000U
static size_t g_other_programs; /* what others have in front of the block */

kstatus_t mpu_user_window_claim(address_space_t *aspace, size_t size) {
    assert(size <= sizeof(g_memory));
    aspace->user_base = (uintptr_t)g_memory;
    aspace->user_limit = (uintptr_t)g_memory + sizeof(g_memory) - 1U;
    if (g_other_programs != 0U) {
        aspace->user_base += g_other_programs;
        aspace->user_limit = aspace->user_base + ((size + GRANULE - 1U) & ~(size_t)(GRANULE - 1U)) - 1U;
        assert(aspace->user_limit < (uintptr_t)g_memory + sizeof(g_memory));
    }
    return K_OK;
}
#else
static bool g_used[PAGES];

void *pmm_alloc_page_ex(uint32_t cls, uint32_t flags) {
    (void)cls;
    assert((flags & PMM_ALLOC_ZERO) == 0U);
    if (step_fails()) return NULL;
    for (uint32_t i = 0; i < PAGES; ++i) {
        if (g_used[i]) continue;
        g_used[i] = true;
        ++g_pages_in_use;
        return memset(g_memory + i * PAGE_SIZE, DIRTY, PAGE_SIZE);
    }
    assert(false);
    return NULL;
}

void pmm_free_page(void *page) {
    const size_t i = (size_t)((uint8_t *)page - g_memory) / PAGE_SIZE;
    assert(i < PAGES && g_used[i]);
    for (uint32_t m = 0; m < PAGES; ++m) assert(g_mappings[m].pa != (uintptr_t)page);
    g_used[i] = false;
    --g_pages_in_use;
}
#endif

void *physmap_phys_to_virt(phys_addr_t physical) { return (void *)(uintptr_t)physical; }

int prot_domain_map_region(prot_domain_t *domain, uintptr_t va, uintptr_t pa, size_t size,
                           uint32_t prot) {
    (void)domain;
    /* The program may look at all of it from here on */
    for (size_t i = 0; i < size; ++i) assert(((const uint8_t *)pa)[i] != DIRTY);
    if (step_fails()) return K_ERR_NO_RESOURCES;
    for (uint32_t i = 0; i < PAGES; ++i) {
        if (g_mappings[i].size != 0U) continue;
        g_mappings[i] = (mapping_t){.va = va, .pa = pa, .size = size, .prot = prot};
        return K_OK;
    }
    assert(false);
    return K_ERR_NO_RESOURCES;
}

#if defined(BHARAT_PROFILE_MPU_ONLY)
static bool g_any_length; /* ARMv8-R, and not the PMP of RISC-V */
bool prot_domain_needs_powers_of_two(void) { return !g_any_length; }
#endif

static mapping_t *mapping_of(uintptr_t va) {
    for (uint32_t i = 0; i < PAGES; ++i)
        if (va >= g_mappings[i].va && va - g_mappings[i].va < g_mappings[i].size)
            return &g_mappings[i];
    return NULL;
}

int prot_domain_unmap_region(prot_domain_t *domain, uintptr_t va, size_t size) {
    (void)domain;
    mapping_t *mapping = mapping_of(va);
    assert(mapping && mapping->va == va && mapping->size == size);
    *mapping = (mapping_t){0};
    return K_OK;
}

int prot_domain_query_region(prot_domain_t *domain, uintptr_t va, uintptr_t *pa, uint32_t *prot) {
    (void)domain;
    const mapping_t *mapping = mapping_of(va);
    if (!mapping) return K_ERR_VM_UNMAPPED;
    *pa = mapping->pa + (va - mapping->va);
    *prot = mapping->prot;
    return K_OK;
}

/* ---- The rest of the kernel ---- */

int aspace_region_reserve(address_space_t *aspace, uintptr_t base, size_t length, uint32_t prot,
                          uint32_t map_flags, vm_inherit_t inherit, vm_region_t **out) {
    (void)aspace; (void)map_flags; (void)inherit;
    if (step_fails()) return K_ERR_QUOTA_EXCEEDED;
    for (uint32_t i = 0; i < REGIONS; ++i) {
        if (g_regions[i].length != 0U) continue;
        g_regions[i] = (vm_region_t){.base = base, .length = length, .prot = prot};
        *out = &g_regions[i];
        return K_OK;
    }
    assert(false);
    return K_ERR_NO_RESOURCES;
}

vm_region_t *aspace_lookup_region(address_space_t *aspace, uintptr_t base) {
    (void)aspace;
    for (uint32_t i = 0; i < REGIONS; ++i)
        if (g_regions[i].length != 0U && g_regions[i].base == base) return &g_regions[i];
    return NULL;
}

int aspace_region_detach(address_space_t *aspace, uintptr_t base) {
    vm_region_t *region = aspace_lookup_region(aspace, base);
    assert(region);
    assert((region->region_flags & VM_REGION_FLAG_OWNS_PAGES) == 0U);
    *region = (vm_region_t){0};
    return K_OK;
}

void aspace_mark_poisoned(address_space_t *aspace) { (void)aspace; assert(false); }

int demand_region_reserve(address_space_t *aspace, uintptr_t base, size_t length, uint32_t prot,
                          uint32_t map_flags, vm_inherit_t inherit, vm_region_t **out) {
    return aspace_region_reserve(aspace, base, length, prot, map_flags, inherit, out);
}

int cap_table_grant(capability_table_t *table, cap_type_t type, uint64_t object,
                    cap_rights_mask_t rights, uint32_t *out) {
    (void)table; (void)type; (void)object; (void)rights;
    if (step_fails()) return -1;
    *out = ++g_caps;
    return 0;
}

int cap_table_revoke(capability_table_t *table, uint32_t cap) {
    (void)table; (void)cap;
    --g_caps;
    return 0;
}

int ipc_endpoint_create_bound(capability_table_t *table, uint32_t *send, uint32_t *receive) {
    (void)table;
    if (step_fails()) return -1;
    *send = ++g_caps;
    *receive = ++g_caps;
    return 0;
}

uint64_t bh_boot_session_id(void) { return 0xB007U; }

bh_elf_machine_t arch_elf_get_expected_machine(bool *supported) {
    *supported = true;
    return BH_ELF_MACHINE_X86_64;
}

void hal_cpu_write_back_code(const void *start, size_t size) {
    (void)start;
    g_written_back += size;
}
void hal_cpu_publish_code(bool in_use) {
    assert(!in_use);
    assert(g_written_back != 0U);
    ++g_published;
}
uint32_t bh_smp_get_online_core_count(void) { return 1U; }
uint32_t hal_cpu_get_id(void) { return 0U; }
size_t string_length(const char *text) { return strlen(text); }
void console_write_raw(const char *text, size_t length) { (void)text; (void)length; }

/* ---- The program: code that starts within a page, and data that is mostly zero ---- */

static uint8_t g_file[FILE_SIZE] __attribute__((aligned(16)));

typedef struct {
    uint8_t ident[16];
    uint16_t type, machine;
    uint32_t version;
    uint64_t entry, phoff, shoff;
    uint32_t flags;
    uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
} file_header_t;

typedef struct {
    uint32_t type, flags;
    uint64_t offset, vaddr, paddr, filesz, memsz, align;
} segment_header_t;

static void make_file(uint64_t base) {
    for (size_t i = 0; i < sizeof(g_file); ++i) g_file[i] = (uint8_t)(1U + i % 200U);
    const file_header_t header = {
        .ident = {0x7F, 'E', 'L', 'F', 2, 1, 1}, .type = base == 0U ? 3U : 2U, .machine = 62U,
        .version = 1U, .entry = base + CODE_AT, .phoff = sizeof(header),
        .ehsize = sizeof(header), .phentsize = sizeof(segment_header_t), .phnum = 2U};
    const segment_header_t segments[2] = {
        {.type = 1U, .flags = 5U, .offset = CODE_AT % PAGE_SIZE, .vaddr = base + CODE_AT,
         .filesz = CODE_FILE, .memsz = CODE_FILE, .align = PAGE_SIZE},
        {.type = 1U, .flags = 6U, .offset = 2U * PAGE_SIZE + DATA_AT % PAGE_SIZE,
         .vaddr = base + DATA_AT, .filesz = DATA_FILE, .memsz = DATA_MEMORY, .align = PAGE_SIZE}};
    memcpy(g_file, &header, sizeof(header));
    memcpy(g_file + sizeof(header), segments, sizeof(segments));
}

static uint8_t byte_at(uintptr_t va) {
    const mapping_t *mapping = mapping_of(va);
    assert(mapping);
    return *(const uint8_t *)(mapping->pa + (va - mapping->va));
}

/* Compares a segment, and everything around it in its pages, with what the file says */
static void check_segment(uintptr_t start, size_t offset, size_t in_file, size_t in_memory) {
    const uintptr_t first = start & ~(uintptr_t)(PAGE_SIZE - 1U);
    const uintptr_t end = (start + in_memory + PAGE_SIZE - 1U) & ~(uintptr_t)(PAGE_SIZE - 1U);
    for (uintptr_t va = first; va < end; ++va) {
        const bool from_file = va >= start && va - start < in_file;
        assert(byte_at(va) == (from_file ? g_file[offset + (va - start)] : 0U));
    }
}

/* fail_at: the step that fails, or 0. Returns whether the program is there, and otherwise
 * checks that nothing of it is. */
static bool load(bh_process_t *process, uint32_t fail_at, size_t limit,
                 bh_user_image_result_t *result) {
    const bh_user_image_t image = {.bytes = g_file, .size = sizeof(g_file),
                                   .flags = BH_USER_IMAGE_BOOTSTRAP_AUTHORITY};
    memset(g_memory, DIRTY, sizeof(g_memory));
    g_steps_left = fail_at;
    g_account.limit = limit;
    const kstatus_t status = bh_user_image_load(process, &g_aspace, &image, result);
    if (status == K_OK) {
        assert(fail_at == 0U || g_steps_left != 0U);
        return true;
    }
    assert(result->aspace == NULL && result->entry_point == 0U);
    assert(g_pages_in_use == 0U && g_account.used == 0U && g_caps == 0U);
    for (uint32_t i = 0; i < PAGES; ++i) assert(g_mappings[i].size == 0U);
    for (uint32_t i = 0; i < REGIONS; ++i) assert(g_regions[i].length == 0U);
    return false;
}

/* What the end of the address space does */
static void unload(void) {
    memset(g_mappings, 0, sizeof(g_mappings));
    memset(g_regions, 0, sizeof(g_regions));
    g_caps = 0U;
    mem_account_uncharge(&g_account, g_account.used);
#if !defined(BHARAT_PROFILE_MPU_ONLY)
    memset(g_used, 0, sizeof(g_used));
#endif
    g_pages_in_use = 0U;
}

#if !defined(BHARAT_PROFILE_MPU_ONLY)
static kstatus_t prepare_start(const personality_start_t *start, uintptr_t *out_sp) {
    assert(start->arguments && start->arguments->arguments == 1U);
    assert(start->stack_page_count == BH_USER_STACK_DEFAULT_SIZE / PAGE_SIZE);
    for (size_t i = 0; i < start->stack_page_count; ++i)
        assert(start->stack_pages[i] ==
               (uint8_t *)mapping_of(start->stack_page_va - i * PAGE_SIZE)->pa);
    if (step_fails()) return K_ERR_OVERFLOW;
    *out_sp = start->stack_page_va + 0x100U;
    return K_OK;
}

/* A program that takes the place of another one: no capabilities, and the process still
 * describes the old one */
static void test_replacement(void) {
    static const personality_ops_t ops = {.prepare_start = prepare_start};
    const personality_arguments_t arguments = {.strings = "x", .size = 2U, .arguments = 1U};
    const bh_user_image_t image = {.bytes = g_file, .size = sizeof(g_file), .name = "next",
                                   .flags = BH_USER_IMAGE_REPLACES, .arguments = &arguments};
    bh_process_t process = {.personality = {.kind = BH_PERSONALITY_LINUX}, .personality_ops = &ops,
                            .brk_start = 0x77U, .brk_current = 0x77U};
    bh_user_image_result_t result;
    uint32_t failures = 0U;
    unload();
    for (;; ++failures) {
        memset(g_memory, DIRTY, sizeof(g_memory));
        g_steps_left = failures + 1U;
        g_account.limit = ~(size_t)0U;
        const kstatus_t status = bh_user_image_load(&process, &g_aspace, &image, &result);
        assert(g_caps == 0U && process.brk_start == 0x77U && process.brk_current == 0x77U);
        if (status == K_OK) break;
        assert(g_pages_in_use == 0U && g_account.used == 0U);
        for (uint32_t i = 0; i < REGIONS; ++i) assert(g_regions[i].length == 0U);
    }
    assert(failures >= 5U && result.startup_va == 0U);
    const uintptr_t end = g_aspace.user_base + DATA_AT + DATA_MEMORY;
    assert(result.brk_start >= end && result.brk_start < end + PAGE_SIZE);
    unload();
}
#endif

static void test_check(uintptr_t base) {
    const bh_personality_kind_t native = BH_PERSONALITY_NATIVE;
    make_file(base);
    assert(bh_user_image_check(native, &g_aspace, g_file, sizeof(g_file)) == K_OK);
    assert(bh_user_image_check(native, &g_aspace, g_file, 100U) == K_ERR_INVALID_ARG);
    assert(bh_user_image_check(native, NULL, g_file, sizeof(g_file)) == K_ERR_INVALID_ARG);
    ((file_header_t *)(void *)g_file)->machine = 40U;
    assert(bh_user_image_check(native, &g_aspace, g_file, sizeof(g_file)) == K_ERR_UNSUPPORTED);
#if !defined(BHARAT_PROFILE_MPU_ONLY)
    make_file(0U); /* native programs are not moved, others are */
    assert(bh_user_image_check(native, &g_aspace, g_file, sizeof(g_file)) == K_ERR_INVALID_ARG);
    assert(bh_user_image_check(BH_PERSONALITY_LINUX, &g_aspace, g_file, sizeof(g_file)) == K_OK);
#endif
    make_file(base);
}

#if defined(BHARAT_PROFILE_MPU_ONLY)
static uint8_t g_xip_flash[16U * PAGE_SIZE] __attribute__((aligned(PAGE_SIZE)));

static void make_xip_file(uint16_t type, uint32_t seg0_flags, uint64_t entry, uint64_t seg0_vaddr) {
    for (size_t i = 0; i < sizeof(g_xip_flash); ++i) {
        g_xip_flash[i] = (uint8_t)(0x40U + (i % 100U));
    }
    const uintptr_t flash_addr = (uintptr_t)g_xip_flash;
    const file_header_t header = {
        .ident = {0x7F, 'E', 'L', 'F', 2, 1, 1},
        .type = type,
        .machine = 62U,
        .version = 1U,
        .entry = entry,
        .phoff = sizeof(header),
        .ehsize = sizeof(header),
        .phentsize = sizeof(segment_header_t),
        .phnum = 2U,
    };
    const segment_header_t segments[2] = {
        {.type = 1U, .flags = seg0_flags, .offset = PAGE_SIZE,
         .vaddr = seg0_vaddr, .paddr = seg0_vaddr,
         .filesz = PAGE_SIZE, .memsz = PAGE_SIZE, .align = PAGE_SIZE},
        {.type = 1U, .flags = 6U, .offset = 2U * PAGE_SIZE,
         .vaddr = 0x1000U, .paddr = flash_addr + 2U * PAGE_SIZE,
         .filesz = DATA_FILE, .memsz = DATA_MEMORY, .align = PAGE_SIZE},
    };
    memcpy(g_xip_flash, &header, sizeof(header));
    memcpy(g_xip_flash + sizeof(header), segments, sizeof(segments));
}

static void test_flash_xip_loader(bh_process_t *process) {
    const uintptr_t flash_addr = (uintptr_t)g_xip_flash;
    bh_user_image_result_t res;

    /* 1. Valid trusted Flash/XIP load */
    unload();
    g_account = (mem_account_t){.limit = ~(size_t)0U};
    make_xip_file(2U, 5U, flash_addr + PAGE_SIZE, flash_addr + PAGE_SIZE);
    bh_user_image_t xip_img = {
        .bytes = g_xip_flash,
        .size = sizeof(g_xip_flash),
        .image_id = 10U,
        .flags = BH_USER_IMAGE_XIP_TRUSTED,
        .name = "xip-app",
        .backing = BH_IMAGE_BACKING_FLASH_XIP,
        .flash_base = flash_addr,
        .flash_size = sizeof(g_xip_flash),
    };
    assert(bh_user_image_load(process, &g_aspace, &xip_img, &res) == K_OK);
    assert(res.entry_point == flash_addr + PAGE_SIZE);
    const mapping_t *code_map = mapping_of(res.entry_point);
    assert(code_map != NULL);
    assert(code_map->pa == res.entry_point);
    assert(code_map->prot == (VM_PROT_USER | VM_PROT_READ | VM_PROT_EXEC));
    /* Private SRAM writable segment is inside g_memory, never executable */
    const mapping_t *data_map = mapping_of(g_aspace.user_base);
    assert(data_map != NULL);
    assert(data_map->prot == (VM_PROT_USER | VM_PROT_READ | VM_PROT_WRITE));
    for (size_t i = 0; i < DATA_FILE; ++i) {
        assert(byte_at(g_aspace.user_base + i) == g_xip_flash[2U * PAGE_SIZE + i]);
    }
    for (size_t i = DATA_FILE; i < DATA_MEMORY; ++i) {
        assert(byte_at(g_aspace.user_base + i) == 0U);
    }
    const size_t expected_sram_charge = g_account.used;
    assert(expected_sram_charge > 0U);

    /* 2. Repeated launch & exit preserves quota and isolation */
    unload();
    g_account = (mem_account_t){.limit = expected_sram_charge};
    assert(bh_user_image_load(process, &g_aspace, &xip_img, &res) == K_OK);
    assert(g_account.used == expected_sram_charge);

    /* 3. Quota below SRAM demand fails cleanly with zero leaked quota */
    unload();
    g_account = (mem_account_t){.limit = expected_sram_charge - 1U};
    assert(bh_user_image_load(process, &g_aspace, &xip_img, &res) != K_OK);
    assert(g_account.used == 0U);

    /* 4. Untrusted XIP backing (missing BH_USER_IMAGE_XIP_TRUSTED) fails closed */
    unload();
    g_account = (mem_account_t){.limit = ~(size_t)0U};
    bh_user_image_t untrusted = xip_img;
    untrusted.flags = 0ULL;
    assert(bh_user_image_load(process, &g_aspace, &untrusted, &res) == K_ERR_DENIED);

    /* 5. Out-of-bounds Flash range rejected */
    bh_user_image_t bad_flash = xip_img;
    bad_flash.flash_base = flash_addr + PAGE_SIZE;
    assert(bh_user_image_load(process, &g_aspace, &bad_flash, &res) == K_ERR_INVALID_ARG);

    /* 6. W^X Flash segment rejected */
    make_xip_file(2U, 7U, flash_addr + PAGE_SIZE, flash_addr + PAGE_SIZE);
    assert(bh_user_image_load(process, &g_aspace, &xip_img, &res) != K_OK);

    /* 7. Unsupported ET_DYN relocation model rejected for static XIP */
    make_xip_file(3U, 5U, flash_addr + PAGE_SIZE, flash_addr + PAGE_SIZE);
    assert(bh_user_image_load(process, &g_aspace, &xip_img, &res) == K_ERR_UNSUPPORTED);

    /* 8. Entry point outside Flash rejected */
    make_xip_file(2U, 5U, 0x1000U, flash_addr + PAGE_SIZE);
    assert(bh_user_image_load(process, &g_aspace, &xip_img, &res) == K_ERR_INVALID_ARG);

    /* 9. Transactional rollback on map failure uncharges SRAM quota */
    unload();
    g_account = (mem_account_t){.limit = ~(size_t)0U};
    make_xip_file(2U, 5U, flash_addr + PAGE_SIZE, flash_addr + PAGE_SIZE);
    g_steps_left = 1U;
    assert(bh_user_image_load(process, &g_aspace, &xip_img, &res) != K_OK);
    g_steps_left = 0U;
    assert(g_account.used == 0U);
    for (uint32_t m = 0; m < PAGES; ++m) assert(g_mappings[m].size == 0U);
    unload();

    /* 10. Static ET_EXEC XIP image exceeding 4 KiB gp-relative SRAM window is rejected */
    make_xip_file(2U, 5U, flash_addr + PAGE_SIZE, flash_addr + PAGE_SIZE);
    segment_header_t *seg1 = (segment_header_t *)(g_xip_flash + sizeof(file_header_t) + sizeof(segment_header_t));
    seg1->vaddr = 0U;
    seg1->memsz = 2U * PAGE_SIZE;
    assert(bh_user_image_load(process, &g_aspace, &xip_img, &res) == K_ERR_UNSUPPORTED);
    unload();

    /* 11. Guard page below stack_base is unmapped and stack is RW (never EXEC) */
    make_xip_file(2U, 5U, flash_addr + PAGE_SIZE, flash_addr + PAGE_SIZE);
    assert(bh_user_image_load(process, &g_aspace, &xip_img, &res) == K_OK);
    const mapping_t *stack_map = mapping_of(res.user_stack_top - PAGE_SIZE);
    assert(stack_map != NULL);
    assert(stack_map->prot == (VM_PROT_USER | VM_PROT_READ | VM_PROT_WRITE));
    const uintptr_t stack_bottom = res.user_stack_top - BHARAT_CONFIG_NATIVE_USER_STACK_SIZE;
    const mapping_t *guard_map = mapping_of(stack_bottom - PAGE_SIZE);
    assert(guard_map == NULL || (guard_map->prot & VM_PROT_WRITE) == 0U);
    unload();
}
#endif

#if defined(BHARAT_PROFILE_MPU_ONLY)
/* Hardware that takes any length needs one region for each part of a program, wherever it lies.
 * What is left is for the memory that the program asks for. */
static void test_any_length(const bh_process_t *process) {
    bh_user_image_result_t result;
    g_any_length = true;
    for (g_other_programs = 0U; g_other_programs < 4U * GRANULE; g_other_programs += GRANULE) {
        unload();
        assert(load((bh_process_t *)process, 0U, ~(size_t)0U, &result));
        uint32_t regions = 0U;
        for (uint32_t i = 0U; i < PAGES; ++i) regions += g_mappings[i].size != 0U;
        assert(regions == 4U); /* code, data, startup page and stack */
    }
    g_other_programs = 0U;
    g_any_length = false;
}
#endif

int main(void) {
#if defined(BHARAT_PROFILE_MPU_ONLY)
    const uintptr_t base = 0U;
#else
    const uintptr_t base = 0x40000000U;
    g_aspace.user_base = base;
    g_aspace.user_limit = 0x50000000U;
#endif
    g_aspace.account = &g_account;
    test_check(base);
    bh_process_t process = {.addr_space = &g_aspace,
                            .security_sandbox_ctx = (capability_table_t *)(uintptr_t)1U};
    bh_user_image_result_t result;

    /* Whatever fails, nothing stays behind */
    uint32_t failures = 0U;
    while (!load(&process, failures + 1U, ~(size_t)0U, &result)) ++failures;
    assert(failures >= 10U);
    const uint32_t pages = g_pages_in_use;
    assert(g_account.used == (size_t)pages * PAGE_SIZE);
    for (uint32_t limit = 0U; limit < pages; ++limit) {
        unload();
        assert(!load(&process, 0U, limit * PAGE_SIZE, &result));
    }
    unload();
    g_long_work_pauses = 0U;
    assert(load(&process, 0U, (size_t)pages * PAGE_SIZE, &result));
#if !defined(BHARAT_PROFILE_MPU_ONLY)
    assert(g_long_work_pauses == pages); /* a more urgent thread waits for one page only */
#else
    assert(g_long_work_pauses != 0U);
#endif

    const uintptr_t at = base == 0U ? g_aspace.user_base : 0U;
    assert(result.entry_point == at + base + CODE_AT && result.aspace == &g_aspace);
    check_segment(at + base + CODE_AT, CODE_AT % PAGE_SIZE, CODE_FILE, CODE_FILE);
    check_segment(at + base + DATA_AT, 2U * PAGE_SIZE + DATA_AT % PAGE_SIZE, DATA_FILE, DATA_MEMORY);
    for (uintptr_t va = result.user_stack_top - BH_USER_STACK_DEFAULT_SIZE;
         va < result.user_stack_top; ++va) assert(byte_at(va) == 0U);
    assert(mapping_of(result.entry_point)->prot == (VM_PROT_USER | VM_PROT_READ | VM_PROT_EXEC));
    assert(mapping_of(result.startup_va)->prot == (VM_PROT_USER | VM_PROT_READ));
    const bharat_user_startup_t *startup = (const void *)mapping_of(result.startup_va)->pa;
    assert(startup->bootstrap.boot_session_id == 0xB007U && startup->bootstrap.flags == 0U);
    assert(g_published != 0U);

    /* The pages go with the address space, and an MPU build frees the whole block then */
    for (uint32_t i = 0; i < REGIONS; ++i) {
        if (g_regions[i].length == 0U) continue;
        const bool owns = (g_regions[i].region_flags & VM_REGION_FLAG_OWNS_PAGES) != 0U;
        assert(owns == (base != 0U));
    }
#if !defined(BHARAT_PROFILE_MPU_ONLY)
    test_replacement();
#else
    test_flash_xip_loader(&process);
    test_any_length(&process);
#endif
    printf("user image loader: %u failing steps, OK\n", failures);
    return 0;
}
