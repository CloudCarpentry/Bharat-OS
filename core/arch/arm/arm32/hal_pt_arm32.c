#include <hal/hal_pt.h>
#include <hal/hal_pt_walk.h>
#include <hal/hal_tlb.h>
#include <hal/hal_mpa.h>
#include <mm.h>
#include <numa.h>
#include <mm/physmap.h>
#include <stdbool.h>

// ARMv7 Short-Descriptor Page Table Entry bits
#define ARM32_PT_L1_TYPE_FAULT 0x0
#define ARM32_PT_L1_TYPE_PAGE  0x1
#define ARM32_PT_L1_TYPE_SECT  0x2

#define ARM32_PT_L2_TYPE_FAULT 0x0
#define ARM32_PT_L2_TYPE_LARGE 0x1
#define ARM32_PT_L2_TYPE_SMALL 0x2
#define ARM32_PT_L2_TYPE_MASK  0x2

#define ARM32_PT_L2_XN (1U << 0) // Execute-Never
#define ARM32_PT_L2_B  (1U << 2) // Bufferable
#define ARM32_PT_L2_C  (1U << 3) // Cacheable
#define ARM32_PT_L2_AP0 (1U << 4) // Access Permission bit 0
#define ARM32_PT_L2_AP1 (1U << 5) // Access Permission bit 1
#define ARM32_PT_L2_TEX0 (1U << 6) // With C and B: write-back, write-allocate
#define ARM32_PT_L2_AP2 (1U << 9) // Access Permission bit 2
#define ARM32_PT_L2_S   (1U << 10) // Shared
#define ARM32_PT_L2_nG  (1U << 11) // Not Global

#define ARM32_PAGE_MASK (~0xFFFU)
#define ARM32_SECTION_SIZE (1U << 20)
#define ARM32_BOOT_MMIO_START 0x08000000U
#define ARM32_BOOT_MMIO_END   0x10000000U
#define ARM32_BOOT_PCI_START  0x3F000000U
#define ARM32_BOOT_PCI_END    0x40000000U
#define ARM32_BOOT_RAM_START  0x40000000U
#define ARM32_BOOT_RAM_END    0x60000000U

#define ARM32_PT_L1_SECT_B   (1U << 2)
#define ARM32_PT_L1_SECT_C   (1U << 3)
#define ARM32_PT_L1_SECT_XN  (1U << 4)
#define ARM32_PT_L1_SECT_AP0 (1U << 10)
#define ARM32_PT_L1_SECT_TEX0 (1U << 12)
#define ARM32_PT_L1_SECT_S   (1U << 16)

/* Page table walks use the same memory attributes as the kernel's own accesses:
 * inner shareable, write-back, write-allocate. */
#define ARM32_TTBR_WALK_ATTRS ((1U << 6) | (1U << 5) | (1U << 3) | (1U << 1))

/* Every root copies the kernel's entries from here up. */
#define ARM32_KERNEL_L1_START 2048U
#define ARM32_L2_TABLE_SIZE   1024U

typedef uint32_t pte_raw_t;

typedef struct {
    pte_raw_t entries[4096]; // 4096 entries * 4 bytes = 16KB L1 table
} pt_l1_t;

typedef struct {
    pte_raw_t entries[256]; // 256 entries * 4 bytes = 1KB L2 table
} pt_l2_t;

static virt_addr_t align_down(virt_addr_t value) {
    return value & ARM32_PAGE_MASK;
}

/* The table walker of every CPU must see a changed entry before what follows. */
static void sync_tables(void) {
    __asm__ volatile("dsb ishst\n\tisb" ::: "memory");
}

static bool arm32_l2_is_small_page(pte_raw_t entry) {
    /*
     * In the ARMv7 short-descriptor format bit 0 is XN for a small page, so
     * executable and execute-never pages encode as 0b10 and 0b11.  Bit 1 is
     * the stable discriminator; comparing both low bits incorrectly treats
     * every non-executable mapping as unmapped.
     */
    return (entry & ARM32_PT_L2_TYPE_MASK) == ARM32_PT_L2_TYPE_SMALL;
}

static uint32_t flags_to_arm32(uint32_t flags) {
    // Basic AP mapping (assuming AP[2:0] = 0b011 for full access in modern AP setup)
    // AP[2] (bit 9) = 0 for R/W, 1 for RO
    // AP[1:0] (bits 5:4) = 01 (Privileged access only), 11 (User & Privileged)
    uint32_t pte_flags = ARM32_PT_L2_TYPE_SMALL;

    // Write-back and shareable: other CPUs and exclusive accesses rely on it
    pte_flags |= ARM32_PT_L2_TEX0 | ARM32_PT_L2_C | ARM32_PT_L2_B | ARM32_PT_L2_S;

    if (flags & HAL_PT_FLAG_DEVICE) {
        pte_flags &= ~(ARM32_PT_L2_TEX0 | ARM32_PT_L2_C | ARM32_PT_L2_B); // Strictly ordered
    }

    if (flags & HAL_PT_FLAG_USER) {
        if (flags & HAL_PT_FLAG_WRITE) {
            pte_flags |= ARM32_PT_L2_AP1 | ARM32_PT_L2_AP0; // 0b11 (User R/W, Priv R/W)
        } else {
            pte_flags |= ARM32_PT_L2_AP2 | ARM32_PT_L2_AP1 | ARM32_PT_L2_AP0; // 0b11 + AP[2]=1 (User RO, Priv RO)
        }
    } else {
        if (flags & HAL_PT_FLAG_WRITE) {
            pte_flags |= ARM32_PT_L2_AP0; // 0b01 (User None, Priv R/W)
        } else {
            pte_flags |= ARM32_PT_L2_AP2 | ARM32_PT_L2_AP0; // 0b01 + AP[2]=1 (User None, Priv RO)
        }
    }

    if (!(flags & HAL_PT_FLAG_EXEC)) {
        pte_flags |= ARM32_PT_L2_XN;
    }

    if (!(flags & HAL_PT_FLAG_GLOBAL)) {
        pte_flags |= ARM32_PT_L2_nG;
    }

    return pte_flags;
}

static uint32_t arm32_to_flags(uint32_t pte_flags) {
    uint32_t flags = HAL_PT_FLAG_READ;

    // Check AP bits
    uint8_t ap = ((pte_flags & ARM32_PT_L2_AP2) ? 4 : 0) |
                 ((pte_flags & ARM32_PT_L2_AP1) ? 2 : 0) |
                 ((pte_flags & ARM32_PT_L2_AP0) ? 1 : 0);

    switch(ap) {
        case 1: // 0b001 Priv R/W
            flags |= HAL_PT_FLAG_WRITE;
            break;
        case 3: // 0b011 Priv R/W, User R/W
            flags |= HAL_PT_FLAG_WRITE | HAL_PT_FLAG_USER;
            break;
        case 5: // 0b101 Priv RO
            break;
        case 7: // 0b111 Priv RO, User RO
            flags |= HAL_PT_FLAG_USER;
            break;
    }

    if (!(pte_flags & ARM32_PT_L2_XN)) flags |= HAL_PT_FLAG_EXEC;
    if (!(pte_flags & ARM32_PT_L2_nG)) flags |= HAL_PT_FLAG_GLOBAL;
    if (!(pte_flags & (ARM32_PT_L2_C | ARM32_PT_L2_B))) flags |= HAL_PT_FLAG_DEVICE;

    return flags;
}

// Scaffold backend for ARM32 (MMU-Lite)
// This implements TRANSLATE_EXEC_MMU_LITE where the kernel has a small permanent
// window and full identity map is not possible.

static translate_backend_kind_t arm32_backend_type(void) { return TRANSLATE_BACKEND_MMU; }
static translate_exec_class_t arm32_exec_class(void) { return TRANSLATE_EXEC_MMU_LITE; }

static void* arm32_phys_to_virt(phys_addr_t phys) { return (void*)(uintptr_t)phys; }
static phys_addr_t arm32_virt_to_phys(const void* virt) { return (phys_addr_t)(uintptr_t)virt; }
static bool arm32_has_linear_physmap(void) { return false; }
static phys_addr_t arm32_linear_physmap_base(void) { return 0; }
static phys_addr_t arm32_linear_physmap_limit(void) { return 0; }

static const hal_translate_ops_t arm32_translate_ops = {
    .backend_type = arm32_backend_type,
    .exec_class = arm32_exec_class,
    .phys_to_virt = arm32_phys_to_virt,
    .virt_to_phys = arm32_virt_to_phys,
    .has_linear_physmap = arm32_has_linear_physmap,
    .linear_physmap_base = arm32_linear_physmap_base,
    .linear_physmap_limit = arm32_linear_physmap_limit,
};

static void map_devices(pt_l1_t *table, uint32_t start, uint32_t end) {
    for (uint32_t base = start; base < end; base += ARM32_SECTION_SIZE) {
        table->entries[base >> 20] = base | ARM32_PT_L1_TYPE_SECT | ARM32_PT_L1_SECT_XN |
                                     ARM32_PT_L1_SECT_AP0;
    }
}

static phys_addr_t arm32_create_address_space(phys_addr_t kernel_root_table) {
    // ARM32 L1 is 16KB, requires 4 contiguous 4K pages
    pmm_block_t block;
    if (pmm_alloc_contiguous(4, PMM_ZONE_ANY, PMM_ALLOC_ZERO, &block) != 0) {
        return 0;
    }

    phys_addr_t root = block.phys_addr;
    mm_count_pt_pages(4);

    pt_l1_t* l1_table = (pt_l1_t*)(uintptr_t)root; // Assume identity map for early tests

    if (kernel_root_table != 0U) {
        pt_l1_t* kernel_l1 = (pt_l1_t*)(uintptr_t)kernel_root_table;
        // Typically higher half is kernel, copy 0x80000000 -> 0xFFFFFFFF (entries 2048->4095)
        for (uint32_t i = ARM32_KERNEL_L1_START; i < 4096U; i++) {
            l1_table->entries[i] = kernel_l1->entries[i];
        }
    }

    /*
     * QEMU enters with the MMU disabled and executes the kernel from the
     * 0x40000000 RAM window.  Each address space owns its bootstrap section
     * descriptors; user mappings may replace a low section with an L2 table
     * without mutating another address space.  AP=001 denies user access.
     */
    const uint32_t section_flags = ARM32_PT_L1_TYPE_SECT |
                                   ARM32_PT_L1_SECT_B |
                                   ARM32_PT_L1_SECT_C |
                                   ARM32_PT_L1_SECT_TEX0 |
                                   ARM32_PT_L1_SECT_S |
                                   ARM32_PT_L1_SECT_AP0;
    /* hal_mm_kernel_ranges() keeps programs out of these. An interrupt handler uses them in
     * whatever address space it finds. */
    map_devices(l1_table, ARM32_BOOT_MMIO_START, ARM32_BOOT_MMIO_END);
    map_devices(l1_table, ARM32_BOOT_PCI_START, ARM32_BOOT_PCI_END);
    for (uint32_t base = ARM32_BOOT_RAM_START; base < ARM32_BOOT_RAM_END;
         base += ARM32_SECTION_SIZE) {
        l1_table->entries[base >> 20] = base | section_flags;
    }
    sync_tables();

    return root;
}

/* The copies of the kernel's top-level entries must never go stale: give each one its
 * second-level table now and keep it for good. */
static int arm32_prepare_kernel_root(phys_addr_t root_pt) {
    pt_l1_t *l1 = (pt_l1_t *)(uintptr_t)root_pt;
    phys_addr_t table = 0U;
    for (uint32_t i = ARM32_KERNEL_L1_START; i < 4096U; i++) {
        uint32_t offset = (i * ARM32_L2_TABLE_SIZE) % PAGE_SIZE; /* four tables fit in a page */
        if (offset == 0U) {
            table = mm_alloc_pt_page();
            if (table == 0U) {
                return -1;
            }
            for (uint32_t j = 0; j < PAGE_SIZE / sizeof(pte_raw_t); j++) {
                ((pte_raw_t *)(uintptr_t)table)[j] = 0U;
            }
        }
        if ((l1->entries[i] & 0x3U) == ARM32_PT_L1_TYPE_FAULT) {
            l1->entries[i] = (uint32_t)(table + offset) | ARM32_PT_L1_TYPE_PAGE;
        }
    }
    sync_tables();
    return 0;
}

static void arm32_destroy_address_space(phys_addr_t root_pt) {
    if (root_pt) {
        pt_l1_t* l1 = (pt_l1_t*)(uintptr_t)root_pt;
        for (int i = 0; i < 2048; i++) { // Free only User half L2 tables
            if ((l1->entries[i] & 0x3) == ARM32_PT_L1_TYPE_PAGE) {
                mm_free_pt_page(l1->entries[i] & 0xFFFFFC00);
            }
            l1->entries[i] = 0; // Prevent double-free logic from lingering pointers
        }
        pmm_block_t block;
        block.phys_addr = root_pt;
        block.page_count = 4;
        block.order = 2;
        pmm_free_pages(&block);
        mm_count_pt_pages(-4);
    }
}

static int arm32_map_page(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t paddr, uint32_t flags) {
    if (root_pt == 0U || paddr == 0U) return -1;

    virt_addr_t aligned_vaddr = align_down(vaddr);
    phys_addr_t aligned_paddr = (phys_addr_t)align_down((virt_addr_t)paddr);

    uint32_t l1_idx = aligned_vaddr >> 20;
    uint32_t l2_idx = (aligned_vaddr >> 12) & 0xFF;

    pt_l1_t* l1_table = (pt_l1_t*)(uintptr_t)root_pt;

    if ((l1_table->entries[l1_idx] & 0x3) != ARM32_PT_L1_TYPE_PAGE) {
        phys_addr_t new_l2 = mm_alloc_pt_page();
        if (!new_l2) return -2;
        pt_l2_t* l2_ptr = (pt_l2_t*)(uintptr_t)new_l2;

        if ((l1_table->entries[l1_idx] & 0x3) == ARM32_PT_L1_TYPE_SECT) {
            uint32_t sect_base = l1_table->entries[l1_idx] & 0xFFF00000;
            uint32_t sect_flags = l1_table->entries[l1_idx] & 0x000FFFFF;
            uint32_t base_l2_flags = ARM32_PT_L2_TYPE_SMALL;

            if (sect_flags & ARM32_PT_L1_SECT_B) base_l2_flags |= ARM32_PT_L2_B;
            if (sect_flags & ARM32_PT_L1_SECT_C) base_l2_flags |= ARM32_PT_L2_C;
            if (sect_flags & ARM32_PT_L1_SECT_TEX0) base_l2_flags |= ARM32_PT_L2_TEX0;

            // Section AP bits -> Small Page AP bits
            // Section AP[0] is bit 10, AP[1] is bit 11, AP[2] is bit 15
            // L2 AP[0] is bit 4, AP[1] is bit 5, AP[2] is bit 9

            // Check original bits 10 and 11
            if (sect_flags & (1 << 10)) base_l2_flags |= ARM32_PT_L2_AP0;
            if (sect_flags & (1 << 11)) base_l2_flags |= ARM32_PT_L2_AP1;
            if (sect_flags & (1 << 15)) base_l2_flags |= ARM32_PT_L2_AP2;

            // Fallback for safe bootstrapping if entirely missing
            if (!(base_l2_flags & (ARM32_PT_L2_AP0 | ARM32_PT_L2_AP1 | ARM32_PT_L2_AP2))) {
                base_l2_flags |= ARM32_PT_L2_AP0; // Default Priv R/W
            }
            if (sect_flags & (1 << 4)) {
                base_l2_flags |= ARM32_PT_L2_XN; // XN bit
            }
            if (sect_flags & (1 << 17)) {
                base_l2_flags |= ARM32_PT_L2_nG; // nG bit
            }
            if (sect_flags & (1 << 16)) {
                base_l2_flags |= ARM32_PT_L2_S; // S bit
            }

            for(int i=0; i<256; i++) {
                l2_ptr->entries[i] = (sect_base + (i << 12)) | base_l2_flags;
            }
        } else {
            for(int i=0; i<256; i++) l2_ptr->entries[i] = 0;
        }

        sync_tables(); /* the new table is complete before a walk can reach it */
        l1_table->entries[l1_idx] = (new_l2 & 0xFFFFFC00) | ARM32_PT_L1_TYPE_PAGE;
    }

    pt_l2_t* l2_table = (pt_l2_t*)(uintptr_t)(l1_table->entries[l1_idx] & 0xFFFFFC00);

    uint32_t pte_flags = flags_to_arm32(flags);
    l2_table->entries[l2_idx] = (aligned_paddr & 0xFFFFF000) | pte_flags;
    sync_tables();

    return 0;
}

static int arm32_unmap_page(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t *unmapped_paddr) {
    if (root_pt == 0U) return -1;

    virt_addr_t aligned_vaddr = align_down(vaddr);

    uint32_t l1_idx = aligned_vaddr >> 20;
    uint32_t l2_idx = (aligned_vaddr >> 12) & 0xFF;

    pt_l1_t* l1_table = (pt_l1_t*)(uintptr_t)root_pt;
    uint32_t l1_type = l1_table->entries[l1_idx] & 0x3;

    if (l1_type == ARM32_PT_L1_TYPE_FAULT) return -2;

    if (l1_type == ARM32_PT_L1_TYPE_SECT) {
        if (unmapped_paddr) {
            *unmapped_paddr = (l1_table->entries[l1_idx] & 0xFFF00000) | (l2_idx << 12);
        }
        return -2;
    }

    if (l1_type != ARM32_PT_L1_TYPE_PAGE) return -2;

    pt_l2_t* l2_table = (pt_l2_t*)(uintptr_t)(l1_table->entries[l1_idx] & 0xFFFFFC00);

    if (!arm32_l2_is_small_page(l2_table->entries[l2_idx])) return -2;

    if (unmapped_paddr) {
        *unmapped_paddr = l2_table->entries[l2_idx] & 0xFFFFF000;
    }

    /* An empty table stays until its address space goes: another CPU can still hold a
     * pointer to it in its walk cache. */
    l2_table->entries[l2_idx] = 0;
    sync_tables();

    return 0;
}

static int arm32_protect_page(phys_addr_t root_pt, virt_addr_t vaddr, uint32_t new_flags) {
    if (root_pt == 0U) return -1;

    virt_addr_t aligned_vaddr = align_down(vaddr);

    uint32_t l1_idx = aligned_vaddr >> 20;
    uint32_t l2_idx = (aligned_vaddr >> 12) & 0xFF;

    pt_l1_t* l1_table = (pt_l1_t*)(uintptr_t)root_pt;
    uint32_t l1_type = l1_table->entries[l1_idx] & 0x3;

    if (l1_type == ARM32_PT_L1_TYPE_FAULT) return -2;

    if (l1_type == ARM32_PT_L1_TYPE_SECT) {
        return -2;
    }

    if (l1_type != ARM32_PT_L1_TYPE_PAGE) return -2;

    pt_l2_t* l2_table = (pt_l2_t*)(uintptr_t)(l1_table->entries[l1_idx] & 0xFFFFFC00);

    if (!arm32_l2_is_small_page(l2_table->entries[l2_idx])) return -2;

    uint32_t paddr = l2_table->entries[l2_idx] & 0xFFFFF000;
    uint32_t pte_flags = flags_to_arm32(new_flags);

    l2_table->entries[l2_idx] = paddr | pte_flags;
    sync_tables();

    return 0;
}

static int arm32_query_page(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t *paddr, uint32_t *flags) {
    if (root_pt == 0U) return -1;

    virt_addr_t aligned_vaddr = align_down(vaddr);

    uint32_t l1_idx = aligned_vaddr >> 20;
    uint32_t l2_idx = (aligned_vaddr >> 12) & 0xFF;

    pt_l1_t* l1_table = (pt_l1_t*)(uintptr_t)root_pt;
    uint32_t l1_type = l1_table->entries[l1_idx] & 0x3;

    if (l1_type == ARM32_PT_L1_TYPE_FAULT) return -2;

    if (l1_type == ARM32_PT_L1_TYPE_SECT) {
        if (paddr) *paddr = (l1_table->entries[l1_idx] & 0xFFF00000) | (l2_idx << 12);
        if (flags) {
            uint32_t sect_flags = l1_table->entries[l1_idx] & 0x000FFFFF;
            uint32_t hal_flags = HAL_PT_FLAG_READ;
            if (sect_flags & ARM32_PT_L1_SECT_AP0) {
                if ((sect_flags & ARM32_PT_L1_SECT_AP0) && !(sect_flags & (1<<15))) {
                    hal_flags |= HAL_PT_FLAG_WRITE;
                }
            } else {
                 hal_flags |= HAL_PT_FLAG_WRITE;
            }
            if (!(sect_flags & (ARM32_PT_L1_SECT_B | ARM32_PT_L1_SECT_C))) {
                hal_flags |= HAL_PT_FLAG_DEVICE;
            }
            hal_flags |= HAL_PT_FLAG_EXEC;
            if (sect_flags & (1 << 4)) {
                hal_flags &= ~HAL_PT_FLAG_EXEC;
            }
            hal_flags |= HAL_PT_FLAG_GLOBAL;
            *flags = hal_flags;
        }
        return 0;
    }

    if (l1_type != ARM32_PT_L1_TYPE_PAGE) return -2;

    pt_l2_t* l2_table = (pt_l2_t*)(uintptr_t)(l1_table->entries[l1_idx] & 0xFFFFFC00);

    if (!arm32_l2_is_small_page(l2_table->entries[l2_idx])) return -2;

    if (paddr) *paddr = l2_table->entries[l2_idx] & 0xFFFFF000;
    if (flags) *flags = arm32_to_flags(l2_table->entries[l2_idx] & ~0xFFFFF000);

    return 0;
}

static const hal_pt_caps_t arm32_pt_caps = {
    .backend_kind = TRANSLATE_BACKEND_MMU,
    .exec_class = TRANSLATE_EXEC_MMU_LITE,
    .supports_sparse_vm = true,
    .supports_demand_fault = true,
    .supports_protect = true,
    .supports_query = true,
    .supports_range_map = false,
    .supports_range_unmap = false,
    .supports_range_protect = false,
    .supports_asid = true,
    .supports_pcid = false,
    .supports_global = true,
    .supports_nx_or_xn = true,
    .supports_ad_bits = false,
    .supports_large_2m = false,
    .supports_large_1g = false,
    .supports_device_memtype = true,
    .supports_writecombine = false,
    .requires_bbm = false,
    .supports_cow_softbit = false,
    .supports_linear_physmap = false,
};

extern hal_tlb_ops_t arm32_hal_tlb_ops;

hal_pt_ops_t arm32_hal_pt_ops = {
    .backend_type          = TRANSLATE_BACKEND_MMU,
    .caps                  = &arm32_pt_caps,
    .create_address_space  = arm32_create_address_space,
    .prepare_kernel_root   = arm32_prepare_kernel_root,
    .destroy_address_space = arm32_destroy_address_space,
    .map_page              = arm32_map_page,
    .unmap_page            = arm32_unmap_page,
    .protect_page          = arm32_protect_page,
    .query_page            = arm32_query_page,
    .map_range             = NULL,
    .unmap_range           = NULL,
    .protect_range         = NULL,
    .query_mapping         = NULL,
};

void arch_hal_pt_init(void) {
    hal_pt_register_ops(&arm32_hal_pt_ops, &arm32_hal_tlb_ops);
}

/* The hardware carries these to every CPU that shares the memory. */
static void arm32_tlbi_page(virt_addr_t vaddr) {
    __asm__ volatile("dsb ishst\n\t"
                     "mcr p15, 0, %0, c8, c3, 3\n\t" /* TLBIMVAAIS */
                     "mcr p15, 0, %0, c7, c1, 6\n\t" /* BPIALLIS */
                     "dsb ish\n\tisb"
                     :: "r"(align_down(vaddr)) : "memory");
}

static void arm32_tlbi_all(void) {
    __asm__ volatile("dsb ishst\n\t"
                     "mcr p15, 0, %0, c8, c3, 0\n\t" /* TLBIALLIS */
                     "mcr p15, 0, %0, c7, c1, 6\n\t"
                     "dsb ish\n\tisb"
                     :: "r"(0) : "memory");
}

/* No address space has an ASID of its own, so one cannot be selected. */
static void arm32_tlb_flush_asid_local(uint16_t asid) {
    (void)asid;
    arm32_tlbi_all();
}

static kstatus_t arm32_tlb_flush_page_broadcast(uint16_t asid, virt_addr_t vaddr) {
    (void)asid;
    arm32_tlbi_page(vaddr);
    return K_OK;
}

static kstatus_t arm32_tlb_flush_all_broadcast(uint16_t asid) {
    (void)asid;
    arm32_tlbi_all();
    return K_OK;
}

static const hal_tlb_caps_t arm32_tlb_caps = {
    .supports_page_flush = true,
    .supports_range_flush = false,
    .supports_aspace_flush = true,
    .supports_all_flush = true,
    .supports_remote_targeted_flush = false,
    .supports_broadcast_flush = true,
    .supports_asid_selective_flush = true,
    .supports_lazy_generation_model = false,
};

hal_tlb_ops_t arm32_hal_tlb_ops = {
    .caps                 = &arm32_tlb_caps,
    .flush_page_local      = arm32_tlbi_page,
    .flush_range_local     = NULL,
    .flush_all_local       = arm32_tlbi_all,
    .flush_asid_local      = arm32_tlb_flush_asid_local,
    .flush_page_remote     = NULL,
    .flush_range_remote    = NULL,
    .flush_all_remote      = NULL,
    .flush_page_broadcast  = arm32_tlb_flush_page_broadcast,
    .flush_range_broadcast = NULL,
    .flush_all_broadcast   = arm32_tlb_flush_all_broadcast,
};

// Override symbol to avoid redefinition if built alongside others
#if defined(__arm__) && !defined(__aarch64__) && !defined(BHARAT_PROFILE_MPU_ONLY) && !defined(PROFILE_MPU_ONLY)
const hal_translate_ops_t* hal_translate_ops(void) {
    return &arm32_translate_ops;
}
#endif

static phys_addr_t arm32_mpa_make_table(uint32_t level) {
    (void)level;
    return arm32_create_address_space(0U);
}

static int arm32_mpa_map_page(phys_addr_t root, virt_addr_t vaddr,
                              phys_addr_t paddr, uint32_t flags) {
    uint32_t hal_flags = HAL_PT_FLAG_READ;
    if ((flags & MPA_CAP_EXEC_PERM) != 0U) hal_flags |= HAL_PT_FLAG_EXEC;
    if ((flags & MPA_CAP_WRITE) != 0U) hal_flags |= HAL_PT_FLAG_WRITE;
    if ((flags & MPA_CAP_USER) != 0U) hal_flags |= HAL_PT_FLAG_USER;
    if ((flags & MPA_CAP_GLOBAL) != 0U) hal_flags |= HAL_PT_FLAG_GLOBAL;
    if ((flags & MPA_CAP_DEVICE) != 0U) hal_flags |= HAL_PT_FLAG_DEVICE;
    return arm32_map_page(root, vaddr, paddr, hal_flags);
}

/* MMU, data cache, branch prediction and instruction cache */
#define ARM32_SCTLR_ON    ((1U << 0) | (1U << 2) | (1U << 11) | (1U << 12))
/* TEX remap and the simplified access model would give the entries another meaning */
#define ARM32_SCTLR_REMAP ((1U << 28) | (1U << 29))

static void arm32_mpa_set_root(phys_addr_t root) {
    uint32_t ttbr0 = (uint32_t)root | ARM32_TTBR_WALK_ATTRS;
    uint32_t ttbcr = 0U;
    uint32_t dacr = 1U; /* Domain 0 client: enforce AP permissions. */
    uint32_t sctlr;

    __asm__ volatile(
        "dsb\n"
        "mcr p15, 0, %1, c2, c0, 2\n"
        "mcr p15, 0, %0, c2, c0, 0\n"
        "mcr p15, 0, %2, c3, c0, 0\n"
        "isb\n"
        "mcr p15, 0, %0, c8, c7, 0\n" /* TLBIALL */
        "mcr p15, 0, %0, c7, c5, 6\n" /* BPIALL */
        "dsb\n"
        "isb\n"
        "mrc p15, 0, %3, c1, c0, 0\n"
        : "+r"(ttbr0), "+r"(ttbcr), "+r"(dacr), "=&r"(sctlr)
        :
        : "memory");

    if ((sctlr & ARM32_SCTLR_ON) != ARM32_SCTLR_ON) {
        sctlr = (sctlr & ~ARM32_SCTLR_REMAP) | ARM32_SCTLR_ON;
        __asm__ volatile(
            "mcr p15, 0, %0, c7, c5, 0\n" /* ICIALLU */
            "dsb\n"
            "isb\n"
            "mcr p15, 0, %0, c1, c0, 0\n"
            "isb\n"
            :: "r"(sctlr) : "memory");
    }
}

static phys_addr_t arm32_mpa_get_root(void) {
    uint32_t sctlr;
    uint32_t ttbr0;
    __asm__ volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(sctlr));
    if ((sctlr & 1U) == 0U) return 0U;
    __asm__ volatile("mrc p15, 0, %0, c2, c0, 0" : "=r"(ttbr0));
    return (phys_addr_t)(ttbr0 & 0xFFFFC000U);
}

static void arm32_mpa_flush_tlb_local(virt_addr_t vaddr, uint16_t asid) {
    (void)asid;
    arm32_tlbi_page(vaddr);
}

static mem_protect_ops_t arm32_mem_protect_ops = {
    .supported_caps = MPA_CAP_VIRT | MPA_CAP_GLOBAL | MPA_CAP_EXEC_PERM |
                      MPA_CAP_WRITE | MPA_CAP_USER | MPA_CAP_DEVICE,
    .cpu_ops = {
        .make_table = arm32_mpa_make_table,
        .map_page = arm32_mpa_map_page,
        .unmap_page = arm32_unmap_page,
        .set_root = arm32_mpa_set_root,
        .flush_tlb_local = arm32_mpa_flush_tlb_local,
        .get_root = arm32_mpa_get_root,
    },
    .iommu_ops = {.probe = NULL},
};

#if defined(BHARAT_PROFILE_MPU_ONLY)
/* These registers belong to an MMU; a CPU with an MPU faults on them. */
mem_protect_ops_t *active_mem_protect = NULL;
#else
mem_protect_ops_t *active_mem_protect = &arm32_mem_protect_ops;
#endif
