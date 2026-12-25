#include "../common/hart_smp.h"
#include <hal/hal_mpa.h>
#include <hal/hal_pt.h>
#include <hal/hal_tlb.h>
#include <mm.h>
#include <numa.h>
#include <mm/physmap.h>
#include <stdbool.h>

// Direct-Map Subsystem Configuration
// For RISC-V Sv39, the kernel virtual offset (high-half map)
const virt_addr_t g_kernel_virt_offset = 0xFFFFFFC000000000ULL;
const size_t g_kernel_physmap_size = 0x4000000000ULL; // 256GB

// RISC-V Sv39 Page Table Entry bits
#define RISCV_PT_V (1ULL << 0) // Valid
#define RISCV_PT_R (1ULL << 1) // Read
#define RISCV_PT_W (1ULL << 2) // Write
#define RISCV_PT_X (1ULL << 3) // Execute
#define RISCV_PT_U (1ULL << 4) // User
#define RISCV_PT_G (1ULL << 5) // Global
#define RISCV_PT_A (1ULL << 6) // Accessed
#define RISCV_PT_D (1ULL << 7) // Dirty

// Reserved for software
#define RISCV_PT_RSW (3ULL << 8)

// Svpbmt bits (PBMT) for memory types
#define RISCV_PT_PBMT_NC (1ULL << 61) // Non-cacheable
#define RISCV_PT_PBMT_IO (2ULL << 61) // Memory-mapped I/O

#define RISCV_PAGE_MASK (~0xFFFULL)
#define RISCV64_BOOT_MMIO_BASE 0x00000000ULL
#define RISCV64_BOOT_RAM_BASE 0x80000000ULL
#define RISCV64_GIGAPAGE_SIZE (1ULL << 30)
#define RISCV64_MEGAPAGE_SIZE (1ULL << 21)

// Arch-private raw descriptor
typedef uint64_t pte_raw_t;

typedef struct {
    pte_raw_t entries[512];
} pt_t;

static bool riscv64_install_bootstrap_gigapage(pt_t *root, phys_addr_t base,
                                               uint64_t flags) {
    phys_addr_t l1_phys = mm_alloc_page(NUMA_NODE_ANY);
    if (l1_phys == 0U) {
        return false;
    }

    pt_t *l1 = (pt_t *)physmap_phys_to_virt(l1_phys);
    if (!l1) {
        mm_free_page(l1_phys);
        return false;
    }

    for (uint64_t i = 0; i < 512U; ++i) {
        phys_addr_t page_base = base + (i * RISCV64_MEGAPAGE_SIZE);
        l1->entries[i] = ((page_base >> 12) << 10) | flags;
    }

    uint64_t vpn2 = (base / RISCV64_GIGAPAGE_SIZE) & 0x1FFU;
    root->entries[vpn2] = ((l1_phys >> 12) << 10) | RISCV_PT_V;
    return true;
}

static virt_addr_t align_down(virt_addr_t value) {
    return value & RISCV_PAGE_MASK;
}


static bool riscv64_is_canonical(virt_addr_t vaddr) {
    /* Canonical check for Sv39: bits [63:38] must match bit 38 */
    int64_t signed_va = (int64_t)vaddr;
    int64_t shifted = signed_va >> 38;
    return (shifted == 0 || shifted == -1);
}

static bool table_empty(pt_t* table) {
    for (size_t i = 0; i < 512; i++) {
        if (table->entries[i] & RISCV_PT_V) {
            return false;
        }
    }
    return true;
}

static void riscv64_pt_destroy_recursive(phys_addr_t table, int level);

static uint64_t flags_to_riscv(uint32_t flags) {
    uint64_t pte_flags = RISCV_PT_V | RISCV_PT_A | RISCV_PT_D; // Pre-set A/D bits for simplicity

    if (flags & HAL_PT_FLAG_READ)  pte_flags |= RISCV_PT_R;
    if (flags & HAL_PT_FLAG_WRITE) pte_flags |= RISCV_PT_W;
    if (flags & HAL_PT_FLAG_EXEC)  pte_flags |= RISCV_PT_X;
    if (flags & HAL_PT_FLAG_USER)  pte_flags |= RISCV_PT_U;
    if (flags & HAL_PT_FLAG_GLOBAL) pte_flags |= RISCV_PT_G;

    return pte_flags;
}

static uint32_t riscv_to_flags(uint64_t pte_flags) {
    uint32_t flags = 0;

    if (pte_flags & RISCV_PT_R) flags |= HAL_PT_FLAG_READ;
    if (pte_flags & RISCV_PT_W) flags |= HAL_PT_FLAG_WRITE;
    if (pte_flags & RISCV_PT_X) flags |= HAL_PT_FLAG_EXEC;
    if (pte_flags & RISCV_PT_U) flags |= HAL_PT_FLAG_USER;
    if (pte_flags & RISCV_PT_G) flags |= HAL_PT_FLAG_GLOBAL;

    return flags;
}

static phys_addr_t riscv64_pt_create_address_space(phys_addr_t kernel_root_table) {
    phys_addr_t root = mm_alloc_page(NUMA_NODE_ANY);
    if (root == 0U) {
        return 0;
    }

    pt_t* l2_table = (pt_t*)physmap_phys_to_virt(root);
    for (int i = 0; i < 512; i++) {
        l2_table->entries[i] = 0;
    }

    // In Sv39, the top half of the L2 table is typically used for kernel space.
    if (kernel_root_table != 0U) {
        pt_t* kernel_l2 = (pt_t*)physmap_phys_to_virt(kernel_root_table);
        for(int i = 256; i < 512; i++) {
            l2_table->entries[i] = kernel_l2->entries[i];
        }
    }

    /*
     * QEMU/OpenSBI enters Bharat-OS with SATP in bare mode.  Until the kernel
     * adopts a high-half root, code, stacks, the direct physical window, and
     * the boot module all live in the first RAM gigapage; the UART, interrupt
     * controller, and timer occupy the low MMIO gigapage.  Install private
     * supervisor-only bootstrap tables in every derived address space so a
     * user mapping can split a leaf without mutating a shared kernel table.
     * RISCV_PT_U is deliberately absent from all bootstrap leaves.
     */
    const uint64_t supervisor_flags = RISCV_PT_V | RISCV_PT_R | RISCV_PT_W |
                                      RISCV_PT_X | RISCV_PT_G | RISCV_PT_A |
                                      RISCV_PT_D;
    /* phys_to_virt starts returning the high direct-map alias as soon as SATP
     * is enabled. A root derived from Bare mode must install that alias too;
     * otherwise the next kernel allocation returns an unmapped pointer. These
     * immutable supervisor gigapage leaves require no shared mutable tables. */
    uint64_t ram_alias = (g_kernel_virt_offset >> 30) & 0x1FFU;
    uint64_t mmio_alias = ((g_kernel_virt_offset + RISCV64_BOOT_RAM_BASE) >> 30) & 0x1FFU;
    if (!(l2_table->entries[ram_alias] & RISCV_PT_V))
        l2_table->entries[ram_alias] = ((RISCV64_BOOT_RAM_BASE >> 12) << 10) | supervisor_flags;
    if (!(l2_table->entries[mmio_alias] & RISCV_PT_V))
        l2_table->entries[mmio_alias] = supervisor_flags;
    if (!riscv64_install_bootstrap_gigapage(l2_table, RISCV64_BOOT_MMIO_BASE,
                                            supervisor_flags) ||
        !riscv64_install_bootstrap_gigapage(l2_table, RISCV64_BOOT_RAM_BASE,
                                            supervisor_flags)) {
        riscv64_pt_destroy_recursive(root, 2);
        return 0;
    }

    return root;
}

/* Every root copies the kernel's top-level entries, so they must never change: give
 * each its next-level table now and keep it for good (see riscv64_pt_unmap_4k). */
static int riscv64_pt_prepare_kernel_root(phys_addr_t root_pt) {
    pt_t *root = (pt_t *)physmap_phys_to_virt(root_pt);
    for (int i = 256; i < 512; i++) {
        if (root->entries[i] & RISCV_PT_V) {
            continue;
        }
        phys_addr_t table = mm_alloc_page(NUMA_NODE_ANY);
        if (!table) {
            return -1;
        }
        pt_t *entries = (pt_t *)physmap_phys_to_virt(table);
        for (int j = 0; j < 512; j++) {
            entries->entries[j] = 0;
        }
        root->entries[i] = ((table >> 12) << 10) | RISCV_PT_V;
    }
    return 0;
}

static void riscv64_pt_destroy_recursive(phys_addr_t table, int level) {
    if (!table) return;

    if (level > 0) {
        pt_t* pt = (pt_t*)physmap_phys_to_virt(table);
        int max_idx = (level == 2) ? 256 : 512; // Free only bottom half (User) of L2
        for (int i = 0; i < max_idx; i++) {
            if (pt->entries[i] & RISCV_PT_V) {
                // If any of R/W/X are set, it's a leaf block descriptor, don't recurse
                if ((pt->entries[i] & (RISCV_PT_R | RISCV_PT_W | RISCV_PT_X)) == 0) {
                    riscv64_pt_destroy_recursive((pt->entries[i] >> 10) << 12, level - 1);
                }
            }
        }
    }
    mm_free_page(table);
}

static void riscv64_pt_destroy_address_space(phys_addr_t root_pt) {
    if (root_pt) {
        riscv64_pt_destroy_recursive(root_pt, 2);
    }
}

static inline bool riscv64_is_leaf(uint64_t entry) {
    return (entry & RISCV_PT_V) && (entry & (RISCV_PT_R | RISCV_PT_W | RISCV_PT_X));
}

static int riscv64_pt_map_4k(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t paddr, uint32_t flags) {
    if (root_pt == 0U || paddr == 0U) return -1;

    virt_addr_t aligned_vaddr = align_down(vaddr);
    if (!riscv64_is_canonical(aligned_vaddr)) return -1;
    phys_addr_t aligned_paddr = (phys_addr_t)align_down((virt_addr_t)paddr);

    uint64_t vpn2 = (aligned_vaddr >> 30) & 0x1FF;
    uint64_t vpn1 = (aligned_vaddr >> 21) & 0x1FF;
    uint64_t vpn0 = (aligned_vaddr >> 12) & 0x1FF;

    pt_t* l2_table = (pt_t*)physmap_phys_to_virt(root_pt);
    if (!l2_table) return -1;

    uint64_t table_flags = RISCV_PT_V; // Intermediate tables only need V bit

    if ((l2_table->entries[vpn2] & RISCV_PT_V) == 0) {
        phys_addr_t new_l1 = mm_alloc_page(NUMA_NODE_ANY);
        if (!new_l1) return -2;
        pt_t* l1_ptr = (pt_t*)physmap_phys_to_virt(new_l1);
        if (l1_ptr) {
            for(int i=0; i<512; i++) l1_ptr->entries[i] = 0;
        }
        l2_table->entries[vpn2] = ((new_l1 >> 12) << 10) | table_flags;
    } else if (riscv64_is_leaf(l2_table->entries[vpn2])) {
        phys_addr_t giga_phys_base = (l2_table->entries[vpn2] >> 10) << 12;
        if ((giga_phys_base + (aligned_vaddr & 0x3FFFFFFF)) == aligned_paddr) {
            return 0;
        }
        uint64_t giga_flags = l2_table->entries[vpn2] & 0x3FF;
        phys_addr_t new_l1 = mm_alloc_page(NUMA_NODE_ANY);
        if (!new_l1) return -2;
        pt_t* l1_ptr = (pt_t*)physmap_phys_to_virt(new_l1);
        if (l1_ptr) {
            for(int i=0; i<512; i++) {
                l1_ptr->entries[i] = (((giga_phys_base + ((uint64_t)i << 21)) >> 12) << 10) | giga_flags;
            }
        }
        l2_table->entries[vpn2] = ((new_l1 >> 12) << 10) | table_flags;
    }

    pt_t* l1_table = (pt_t*)physmap_phys_to_virt((l2_table->entries[vpn2] >> 10) << 12);
    if (!l1_table) return -1;

    if ((l1_table->entries[vpn1] & RISCV_PT_V) == 0) {
        phys_addr_t new_l0 = mm_alloc_page(NUMA_NODE_ANY);
        if (!new_l0) return -2;
        pt_t* l0_ptr = (pt_t*)physmap_phys_to_virt(new_l0);
        if (l0_ptr) {
            for(int i=0; i<512; i++) l0_ptr->entries[i] = 0;
        }
        l1_table->entries[vpn1] = ((new_l0 >> 12) << 10) | table_flags;
    } else if (riscv64_is_leaf(l1_table->entries[vpn1])) {
        phys_addr_t mega_phys_base = (l1_table->entries[vpn1] >> 10) << 12;
        if ((mega_phys_base + (aligned_vaddr & 0x1FFFFF)) == aligned_paddr) {
            return 0;
        }
        uint64_t mega_flags = l1_table->entries[vpn1] & 0x3FF;
        phys_addr_t new_l0 = mm_alloc_page(NUMA_NODE_ANY);
        if (!new_l0) return -2;
        pt_t* l0_ptr = (pt_t*)physmap_phys_to_virt(new_l0);
        if (l0_ptr) {
            for(int i=0; i<512; i++) {
                l0_ptr->entries[i] = (((mega_phys_base + ((uint64_t)i << 12)) >> 12) << 10) | mega_flags;
            }
        }
        l1_table->entries[vpn1] = ((new_l0 >> 12) << 10) | table_flags;
    }

    pt_t* l0_table = (pt_t*)physmap_phys_to_virt((l1_table->entries[vpn1] >> 10) << 12);
    if (!l0_table) return -1;

    uint64_t pte_flags = flags_to_riscv(flags);
    l0_table->entries[vpn0] = ((aligned_paddr >> 12) << 10) | pte_flags;

    return 0;
}

static int riscv64_pt_unmap_4k(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t *unmapped_paddr) {
    if (root_pt == 0U) return -1;

    virt_addr_t aligned_vaddr = align_down(vaddr);
    if (!riscv64_is_canonical(aligned_vaddr)) return -1;

    uint64_t vpn2 = (aligned_vaddr >> 30) & 0x1FF;
    uint64_t vpn1 = (aligned_vaddr >> 21) & 0x1FF;
    uint64_t vpn0 = (aligned_vaddr >> 12) & 0x1FF;

    pt_t* l2_table = (pt_t*)physmap_phys_to_virt(root_pt);
    if (!l2_table || (l2_table->entries[vpn2] & RISCV_PT_V) == 0 || riscv64_is_leaf(l2_table->entries[vpn2])) return -2;
    pt_t* l1_table = (pt_t*)physmap_phys_to_virt((l2_table->entries[vpn2] >> 10) << 12);
    if (!l1_table || (l1_table->entries[vpn1] & RISCV_PT_V) == 0 || riscv64_is_leaf(l1_table->entries[vpn1])) return -2;
    pt_t* l0_table = (pt_t*)physmap_phys_to_virt((l1_table->entries[vpn1] >> 10) << 12);

    if (!l0_table || (l0_table->entries[vpn0] & RISCV_PT_V) == 0) return -2;

    if (unmapped_paddr) {
        *unmapped_paddr = (l0_table->entries[vpn0] >> 10) << 12;
    }

    l0_table->entries[vpn0] = 0;

    if (table_empty(l0_table)) {
        mm_free_page((l1_table->entries[vpn1] >> 10) << 12);
        l1_table->entries[vpn1] = 0;
        if (vpn2 < 256U && table_empty(l1_table)) {
            mm_free_page((l2_table->entries[vpn2] >> 10) << 12);
            l2_table->entries[vpn2] = 0;
        }
    }

    return 0;
}

static int riscv64_pt_protect_4k(phys_addr_t root_pt, virt_addr_t vaddr, uint32_t new_flags) {
    if (root_pt == 0U) return -1;

    virt_addr_t aligned_vaddr = align_down(vaddr);
    if (!riscv64_is_canonical(aligned_vaddr)) return -1;

    uint64_t vpn2 = (aligned_vaddr >> 30) & 0x1FF;
    uint64_t vpn1 = (aligned_vaddr >> 21) & 0x1FF;
    uint64_t vpn0 = (aligned_vaddr >> 12) & 0x1FF;

    pt_t* l2_table = (pt_t*)physmap_phys_to_virt(root_pt);
    if (!l2_table || (l2_table->entries[vpn2] & RISCV_PT_V) == 0 || riscv64_is_leaf(l2_table->entries[vpn2])) return -2;
    pt_t* l1_table = (pt_t*)physmap_phys_to_virt((l2_table->entries[vpn2] >> 10) << 12);
    if (!l1_table || (l1_table->entries[vpn1] & RISCV_PT_V) == 0 || riscv64_is_leaf(l1_table->entries[vpn1])) return -2;
    pt_t* l0_table = (pt_t*)physmap_phys_to_virt((l1_table->entries[vpn1] >> 10) << 12);

    if (!l0_table || (l0_table->entries[vpn0] & RISCV_PT_V) == 0) return -2;

    uint64_t paddr = (l0_table->entries[vpn0] >> 10) << 12;
    uint64_t pte_flags = flags_to_riscv(new_flags);

    l0_table->entries[vpn0] = ((paddr >> 12) << 10) | pte_flags;

    return 0;
}

static int riscv64_pt_query_page(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t *paddr, uint32_t *flags) {
    if (root_pt == 0U) return -1;

    virt_addr_t aligned_vaddr = align_down(vaddr);
    if (!riscv64_is_canonical(aligned_vaddr)) return -1;

    uint64_t vpn2 = (aligned_vaddr >> 30) & 0x1FF;
    uint64_t vpn1 = (aligned_vaddr >> 21) & 0x1FF;
    uint64_t vpn0 = (aligned_vaddr >> 12) & 0x1FF;

    pt_t* l2_table = (pt_t*)physmap_phys_to_virt(root_pt);
    if (!l2_table || (l2_table->entries[vpn2] & RISCV_PT_V) == 0) return -2;

    if (riscv64_is_leaf(l2_table->entries[vpn2])) {
        if (paddr) *paddr = ((l2_table->entries[vpn2] >> 10) << 12) + (aligned_vaddr & 0x3FFFFFFF);
        if (flags) *flags = riscv_to_flags(l2_table->entries[vpn2]);
        return 0;
    }

    pt_t* l1_table = (pt_t*)physmap_phys_to_virt((l2_table->entries[vpn2] >> 10) << 12);
    if (!l1_table || (l1_table->entries[vpn1] & RISCV_PT_V) == 0) return -2;

    if (riscv64_is_leaf(l1_table->entries[vpn1])) {
        if (paddr) *paddr = ((l1_table->entries[vpn1] >> 10) << 12) + (aligned_vaddr & 0x1FFFFF);
        if (flags) *flags = riscv_to_flags(l1_table->entries[vpn1]);
        return 0;
    }

    pt_t* l0_table = (pt_t*)physmap_phys_to_virt((l1_table->entries[vpn1] >> 10) << 12);
    if (!l0_table || (l0_table->entries[vpn0] & RISCV_PT_V) == 0) return -2;

    if (paddr) *paddr = (l0_table->entries[vpn0] >> 10) << 12;
    if (flags) *flags = riscv_to_flags(l0_table->entries[vpn0] & ~RISCV_PAGE_MASK);

    return 0;
}

static int riscv64_pt_map_page(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t paddr, uint32_t flags) {
    return riscv64_pt_map_4k(root_pt, vaddr, paddr, flags);
}

static int riscv64_pt_unmap_page(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t *unmapped_paddr) {
    return riscv64_pt_unmap_4k(root_pt, vaddr, unmapped_paddr);
}

static int riscv64_pt_protect_page(phys_addr_t root_pt, virt_addr_t vaddr, uint32_t new_flags) {
    return riscv64_pt_protect_4k(root_pt, vaddr, new_flags);
}

static int riscv64_pt_query_mapping(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t *paddr, size_t *mapped_size, uint32_t *flags) {
    int rc = riscv64_pt_query_page(root_pt, vaddr, paddr, flags);
    if (rc != 0) return rc;
    if (mapped_size) *mapped_size = PAGE_SIZE;
    return 0;
}

static translate_backend_kind_t riscv64_backend_type(void) { return TRANSLATE_BACKEND_MMU; }
static translate_exec_class_t riscv64_exec_class(void) { return TRANSLATE_EXEC_MMU_FULL; }

static void* riscv64_phys_to_virt(phys_addr_t phys) {
    uint64_t satp;
    asm volatile("csrr %0, satp" : "=r"(satp));
    if ((satp >> 60) == 0) {
        return (void*)phys; // MMU is disabled (Bare mode), return identity mapping
    }
    if (phys >= 0x80000000ULL) {
        return (void*)(g_kernel_virt_offset + (phys - 0x80000000ULL));
    }
    return (void*)(g_kernel_virt_offset + 0x80000000ULL + phys);
}

static phys_addr_t riscv64_virt_to_phys(const void* virt) {
    uintptr_t v = (uintptr_t)virt;
    uint64_t satp;
    asm volatile("csrr %0, satp" : "=r"(satp));
    if ((satp >> 60) == 0) {
        return (phys_addr_t)v; // MMU is disabled (Bare mode), return identity mapping
    }
    if (v >= (g_kernel_virt_offset + 0x80000000ULL)) {
        return (phys_addr_t)(v - (g_kernel_virt_offset + 0x80000000ULL));
    }
    if (v >= g_kernel_virt_offset) {
        return (phys_addr_t)(v - g_kernel_virt_offset + 0x80000000ULL);
    }
    return (phys_addr_t)v;
}

static bool riscv64_has_linear_physmap(void) { 
    uint64_t satp;
    asm volatile("csrr %0, satp" : "=r"(satp));
    return (satp >> 60) != 0;
}
static phys_addr_t riscv64_linear_physmap_base(void) { return g_kernel_virt_offset; }
static phys_addr_t riscv64_linear_physmap_limit(void) { return g_kernel_virt_offset + g_kernel_physmap_size; }

static const hal_translate_ops_t riscv64_translate_ops = {
    .backend_type = riscv64_backend_type,
    .exec_class = riscv64_exec_class,
    .phys_to_virt = riscv64_phys_to_virt,
    .virt_to_phys = riscv64_virt_to_phys,
    .has_linear_physmap = riscv64_has_linear_physmap,
    .linear_physmap_base = riscv64_linear_physmap_base,
    .linear_physmap_limit = riscv64_linear_physmap_limit,
};

#if !defined(BHARAT_PROFILE_MPU_ONLY) && !defined(PROFILE_MPU_ONLY)
const hal_translate_ops_t* hal_translate_ops(void) {
    return &riscv64_translate_ops;
}
#endif

static const hal_pt_caps_t riscv64_pt_caps = {
    .backend_kind = TRANSLATE_BACKEND_MMU,
    .exec_class = TRANSLATE_EXEC_MMU_FULL,
    .supports_sparse_vm = true,
    .supports_demand_fault = true,
    .supports_protect = true,
    .supports_query = true,
    .supports_range_map = true,
    .supports_range_unmap = true,
    .supports_range_protect = true,
    .supports_asid = true,
    .supports_pcid = false,
    .supports_global = true,
    .supports_nx_or_xn = true,
    .supports_ad_bits = true,
    .supports_large_2m = false,
    .supports_large_1g = false,
    .supports_device_memtype = false,
    .supports_writecombine = false,
    .requires_bbm = false,
    .supports_cow_softbit = true,
    .supports_linear_physmap = true,
};

extern hal_tlb_ops_t riscv64_hal_tlb_ops;

hal_pt_ops_t riscv64_hal_pt_ops = {
    .backend_type          = TRANSLATE_BACKEND_MMU,
    .caps                  = &riscv64_pt_caps,
    .create_address_space  = riscv64_pt_create_address_space,
    .destroy_address_space = riscv64_pt_destroy_address_space,
    .prepare_kernel_root   = riscv64_pt_prepare_kernel_root,
    .map_page              = riscv64_pt_map_page,
    .unmap_page            = riscv64_pt_unmap_page,
    .protect_page          = riscv64_pt_protect_page,
    .query_page            = riscv64_pt_query_page,
    .map_range             = NULL,
    .unmap_range           = NULL,
    .protect_range         = NULL,
    .query_mapping         = riscv64_pt_query_mapping,
};

void arch_hal_pt_init(void) {
    hal_pt_register_ops(&riscv64_hal_pt_ops, &riscv64_hal_tlb_ops);
}

static const hal_tlb_caps_t riscv64_tlb_caps = {
    .supports_page_flush = true,
    .supports_range_flush = false,
    .supports_aspace_flush = true,
    .supports_all_flush = true,
    .supports_remote_targeted_flush = false,
    .supports_broadcast_flush = true, /* done by the firmware */
    .supports_asid_selective_flush = true,
    .supports_lazy_generation_model = false,
};

static void riscv64_tlb_flush_page_local(virt_addr_t vaddr) {
    asm volatile(
        "sfence.vma %0\n"
        :: "r"(vaddr) : "memory"
    );
}

static void riscv64_tlb_flush_all_local(void) {
    asm volatile("sfence.vma\n" ::: "memory");
}

static void riscv64_tlb_flush_asid_local(uint16_t asid) {
    asm volatile(
        "sfence.vma zero, %0\n"
        :: "r"(asid) : "memory"
    );
}

static void riscv64_tlb_flush_page_remote(uint16_t target_core, uint16_t asid, virt_addr_t vaddr) {
    (void)target_core;
    (void)asid;
    (void)vaddr;
    // Handled by URPC or architectural IPI in RISC-V
}

static void riscv64_tlb_flush_all_remote(uint16_t target_core, uint16_t asid) {
    (void)target_core;
    (void)asid;
}

hal_tlb_ops_t riscv64_hal_tlb_ops = {
    .caps                 = &riscv64_tlb_caps,
    .flush_page_local      = riscv64_tlb_flush_page_local,
    .flush_all_local       = riscv64_tlb_flush_all_local,
    .flush_asid_local      = riscv64_tlb_flush_asid_local,
    .flush_page_remote     = riscv64_tlb_flush_page_remote,
    .flush_all_remote      = riscv64_tlb_flush_all_remote,
    .flush_page_broadcast  = riscv_tlb_flush_page_broadcast,
    .flush_range_broadcast = riscv_tlb_flush_range_broadcast,
    .flush_all_broadcast   = riscv_tlb_flush_all_broadcast,
};

// Implement the specific functions from mem_protect_cpu_ops

static phys_addr_t riscv64_mpa_make_table(uint32_t level) {
    (void)level;
    phys_addr_t pt = mm_alloc_page(NUMA_NODE_ANY);
    if (pt) {
        pt_t* ptr = (pt_t*)physmap_phys_to_virt(pt);
        for(int i = 0; i < 512; i++) ptr->entries[i] = 0;
    }
    return pt;
}

static int riscv64_mpa_map_page(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t paddr, uint32_t flags) {
    uint32_t hal_flags = HAL_PT_FLAG_READ;
    if (flags & MPA_CAP_EXEC_PERM) hal_flags |= HAL_PT_FLAG_EXEC;
    if (flags & MPA_CAP_USER) hal_flags |= HAL_PT_FLAG_USER;
    if (flags & MPA_CAP_GLOBAL) hal_flags |= HAL_PT_FLAG_GLOBAL;
    if (flags & MPA_CAP_DEVICE) hal_flags |= HAL_PT_FLAG_DEVICE;
    if (flags & MPA_CAP_WRITE) hal_flags |= HAL_PT_FLAG_WRITE;

    return riscv64_pt_map_4k(root_pt, vaddr, paddr, hal_flags);
}

static int riscv64_mpa_unmap_page(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t *unmapped_paddr) {
    return riscv64_pt_unmap_4k(root_pt, vaddr, unmapped_paddr);
}

static void riscv64_mpa_set_root(phys_addr_t root) {
    // Sv39 configuration: MODE = 8
    uint64_t satp = (8ULL << 60) | (root >> 12);
    __asm__ volatile("csrw satp, %0" :: "r"(satp) : "memory");
    __asm__ volatile("sfence.vma zero, zero" ::: "memory");
    __asm__ volatile(".word 0x0000100f" ::: "memory"); /* fence.i, see hal_cpu_publish_code() */
}

static void riscv64_mpa_flush_tlb_local(virt_addr_t vaddr, uint16_t asid) {
    (void)asid;
    __asm__ volatile("sfence.vma %0" :: "r"(vaddr) : "memory");
}

static phys_addr_t riscv64_mpa_get_root(void) {
    uint64_t satp;
    __asm__ volatile("csrr %0, satp" : "=r"(satp));
    return (satp & ((1ULL << 44) - 1)) << 12; // PPN is lower 44 bits, physical address is PPN << 12
}

mem_protect_ops_t riscv64_mem_protect_ops = {
    .supported_caps = MPA_CAP_VIRT | MPA_CAP_ASID | MPA_CAP_GLOBAL | MPA_CAP_EXEC_PERM | MPA_CAP_WRITE | MPA_CAP_USER | MPA_CAP_DEVICE,
    .cpu_ops = {
        .make_table = riscv64_mpa_make_table,
        .map_page = riscv64_mpa_map_page,
        .unmap_page = riscv64_mpa_unmap_page,
        .set_root = riscv64_mpa_set_root,
        .flush_tlb_local = riscv64_mpa_flush_tlb_local,
        .get_root = riscv64_mpa_get_root,
    },
    .iommu_ops = {
        .probe = NULL, // Could be linked to RISC-V IOMMU probe later
    }
};

mem_protect_ops_t *active_mem_protect = &riscv64_mem_protect_ops;
