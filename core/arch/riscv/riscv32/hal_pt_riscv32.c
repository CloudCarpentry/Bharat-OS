#include "atomic.h"
#include "../common/hart_smp.h"
#include <hal/hal_pt.h>
#include <hal/hal_pt_walk.h>
#include <hal/hal_tlb.h>
#include <hal/hal_mpa.h>
#include <mm.h>
#include <numa.h>
#include <mm/physmap.h>
#include <stdbool.h>

// RV32 Sv32 Page Table Entry bits
#define RISCV32_PT_V (1UL << 0) // Valid
#define RISCV32_PT_R (1UL << 1) // Read
#define RISCV32_PT_W (1UL << 2) // Write
#define RISCV32_PT_X (1UL << 3) // Execute
#define RISCV32_PT_U (1UL << 4) // User
#define RISCV32_PT_G (1UL << 5) // Global
#define RISCV32_PT_A (1UL << 6) // Accessed
#define RISCV32_PT_D (1UL << 7) // Dirty

#define RISCV32_PAGE_MASK (~0xFFFUL)
#define RISCV32_MEGAPAGE_SIZE (1UL << 22)
#define RISCV32_BOOT_MMIO_START 0x00000000UL
#define RISCV32_BOOT_MMIO_END   0x40000000UL
#define RISCV32_BOOT_RAM_START 0x80000000UL
#define RISCV32_BOOT_RAM_END   0xA0000000UL

typedef uint32_t pte_raw_t;

typedef struct {
    pte_raw_t entries[1024];
} pt_t;

static virt_addr_t align_down(virt_addr_t value) {
    return value & RISCV32_PAGE_MASK;
}

static uint32_t flags_to_riscv(uint32_t flags) {
    uint32_t pte_flags = RISCV32_PT_V | RISCV32_PT_A | RISCV32_PT_D;

    if (flags & HAL_PT_FLAG_READ)  pte_flags |= RISCV32_PT_R;
    if (flags & HAL_PT_FLAG_WRITE) pte_flags |= RISCV32_PT_W;
    if (flags & HAL_PT_FLAG_EXEC)  pte_flags |= RISCV32_PT_X;
    if (flags & HAL_PT_FLAG_USER)  pte_flags |= RISCV32_PT_U;
    if (flags & HAL_PT_FLAG_GLOBAL) pte_flags |= RISCV32_PT_G;

    return pte_flags;
}

static uint32_t riscv_to_flags(uint32_t pte_flags) {
    uint32_t flags = 0;

    if (pte_flags & RISCV32_PT_R) flags |= HAL_PT_FLAG_READ;
    if (pte_flags & RISCV32_PT_W) flags |= HAL_PT_FLAG_WRITE;
    if (pte_flags & RISCV32_PT_X) flags |= HAL_PT_FLAG_EXEC;
    if (pte_flags & RISCV32_PT_U) flags |= HAL_PT_FLAG_USER;
    if (pte_flags & RISCV32_PT_G) flags |= HAL_PT_FLAG_GLOBAL;

    return flags;
}

// Scaffold backend for RISCV32 (MMU-Lite)
// This implements TRANSLATE_EXEC_MMU_LITE where the kernel has a small permanent
// window and full identity map is not possible.

static translate_backend_kind_t riscv32_backend_type(void) { return TRANSLATE_BACKEND_MMU; }
static translate_exec_class_t riscv32_exec_class(void) { return TRANSLATE_EXEC_MMU_LITE; }

// We don't have a direct map on RV32 typically, assuming a specific kernel layout or no linear map
static void* riscv32_phys_to_virt(phys_addr_t phys) { return (void *)(uintptr_t)phys; }
static phys_addr_t riscv32_virt_to_phys(const void* virt) { return (phys_addr_t)(uintptr_t)virt; }
static bool riscv32_has_linear_physmap(void) { return false; }
static phys_addr_t riscv32_linear_physmap_base(void) { return 0; }
static phys_addr_t riscv32_linear_physmap_limit(void) { return 0; }

static const hal_translate_ops_t riscv32_translate_ops = {
    .backend_type = riscv32_backend_type,
    .exec_class = riscv32_exec_class,
    .phys_to_virt = riscv32_phys_to_virt,
    .virt_to_phys = riscv32_virt_to_phys,
    .has_linear_physmap = riscv32_has_linear_physmap,
    .linear_physmap_base = riscv32_linear_physmap_base,
    .linear_physmap_limit = riscv32_linear_physmap_limit,
};

static phys_addr_t riscv32_create_address_space(phys_addr_t kernel_root_table) {
    phys_addr_t root = mm_alloc_pt_page();
    if (root == 0U) {
        return 0;
    }

    pt_t* l1_table = (pt_t*)(uintptr_t)root; // Note: In absence of phys_to_virt, we assume direct identity mapped memory for root PT in tests/early boot
    for (int i = 0; i < 1024; i++) {
        l1_table->entries[i] = 0;
    }

    if (kernel_root_table != 0U) {
        pt_t* kernel_l1 = (pt_t*)(uintptr_t)kernel_root_table;
        for(int i = 512; i < 1024; i++) {
            l1_table->entries[i] = kernel_l1->entries[i];
        }
    }

    /*
     * OpenSBI starts RV32 with SATP in bare mode and QEMU virt RAM begins at
     * 0x80000000.  Give each address space private supervisor-only Sv32 leaf
     * mappings for that bootstrap window.  User mappings never inherit U and
     * may split a leaf without mutating another address space.
     */
    const uint32_t supervisor_flags = RISCV32_PT_V | RISCV32_PT_R |
                                      RISCV32_PT_W | RISCV32_PT_X |
                                      RISCV32_PT_G | RISCV32_PT_A |
                                      RISCV32_PT_D;
    for (uint32_t base = RISCV32_BOOT_MMIO_START; base < RISCV32_BOOT_MMIO_END;
         base += RISCV32_MEGAPAGE_SIZE) {
        uint32_t vpn1 = base >> 22;
        l1_table->entries[vpn1] = ((base >> 12) << 10) | supervisor_flags;
    }
    for (uint32_t base = RISCV32_BOOT_RAM_START; base < RISCV32_BOOT_RAM_END;
         base += RISCV32_MEGAPAGE_SIZE) {
        uint32_t vpn1 = base >> 22;
        l1_table->entries[vpn1] = ((base >> 12) << 10) | supervisor_flags;
    }

    return root;
}

/* Every root copies the kernel's top-level entries, so they must never change: give
 * each its next-level table now and keep it for good (see riscv32_unmap_page). */
static int riscv32_prepare_kernel_root(phys_addr_t root_pt) {
    pt_t *root = (pt_t *)(uintptr_t)root_pt;
    for (int i = 512; i < 1024; i++) {
        if (root->entries[i] & RISCV32_PT_V) {
            continue;
        }
        phys_addr_t table = mm_alloc_pt_page();
        if (table == 0U) {
            return -1;
        }
        pt_t *entries = (pt_t *)(uintptr_t)table;
        for (int j = 0; j < 1024; j++) {
            entries->entries[j] = 0;
        }
        root->entries[i] = (uint32_t)((table >> 12) << 10) | RISCV32_PT_V;
    }
    return 0;
}

/* The table belongs to the kernel root, which only lent it. */
static bool riscv32_is_shared_table(int index, uint32_t entry) {
    extern phys_addr_t vmm_get_kernel_root(void);
    const pt_t *kernel = (const pt_t *)(uintptr_t)vmm_get_kernel_root();
    return index >= 512 && kernel && kernel->entries[index] == entry;
}

static void riscv32_pt_destroy_recursive(phys_addr_t table, int level) {
    if (!table) return;

    if (level > 0) {
        pt_t* pt = (pt_t*)(uintptr_t)table;
        for (int i = 0; i < 1024; i++) {
            if (pt->entries[i] & RISCV32_PT_V) {
                if ((pt->entries[i] & (RISCV32_PT_R | RISCV32_PT_W | RISCV32_PT_X)) == 0 &&
                    !riscv32_is_shared_table(i, pt->entries[i])) {
                    riscv32_pt_destroy_recursive((pt->entries[i] >> 10) << 12, level - 1);
                }
            }
            // Clear only user mappings to avoid touching shared kernel mappings just in case
            if (level != 1 || i < 512) {
                pt->entries[i] = 0;
            }
        }
    }
    mm_free_pt_page(table);
}

static void riscv32_destroy_address_space(phys_addr_t root_pt) {
    if (root_pt) {
        riscv32_pt_destroy_recursive(root_pt, 1);
    }
}

static int riscv32_map_page(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t paddr, uint32_t flags) {
    if (root_pt == 0U || paddr == 0U) return -1;

    virt_addr_t aligned_vaddr = align_down(vaddr);
    phys_addr_t aligned_paddr = (phys_addr_t)align_down((virt_addr_t)paddr);

    uint32_t vpn1 = (aligned_vaddr >> 22) & 0x3FF;
    uint32_t vpn0 = (aligned_vaddr >> 12) & 0x3FF;

    pt_t* l1_table = (pt_t*)(uintptr_t)root_pt;

    uint32_t table_flags = RISCV32_PT_V;

    if ((l1_table->entries[vpn1] & RISCV32_PT_V) == 0) {
        phys_addr_t new_l0 = mm_alloc_pt_page();
        if (!new_l0) return -2;
        pt_t* l0_ptr = (pt_t*)(uintptr_t)new_l0;
        for(int i=0; i<1024; i++) l0_ptr->entries[i] = 0;
        smp_wmb(); /* the new table is complete before a walk can reach it */
        l1_table->entries[vpn1] = ((new_l0 >> 12) << 10) | table_flags;
    } else if ((l1_table->entries[vpn1] &
                (RISCV32_PT_R | RISCV32_PT_W | RISCV32_PT_X)) != 0U) {
        uint32_t leaf = l1_table->entries[vpn1];
        phys_addr_t mega_base = (phys_addr_t)((leaf >> 10) << 12);
        phys_addr_t new_l0 = mm_alloc_pt_page();
        if (!new_l0) return -2;
        pt_t *l0_ptr = (pt_t *)(uintptr_t)new_l0;
        uint32_t leaf_flags = leaf & 0x3FFU;
        for (uint32_t i = 0; i < 1024U; ++i) {
            phys_addr_t page_base = mega_base + (i << 12);
            l0_ptr->entries[i] = ((page_base >> 12) << 10) | leaf_flags;
        }
        smp_wmb();
        l1_table->entries[vpn1] = ((new_l0 >> 12) << 10) | table_flags;
    }

    pt_t* l0_table = (pt_t*)(uintptr_t)((l1_table->entries[vpn1] >> 10) << 12);

    uint32_t pte_flags = flags_to_riscv(flags);
    // W=1 R=0 is reserved and invalid in Sv32
    if ((pte_flags & RISCV32_PT_W) && !(pte_flags & RISCV32_PT_R)) {
        return -2;
    }

    l0_table->entries[vpn0] = ((aligned_paddr >> 12) << 10) | pte_flags;

    return 0;
}

static int riscv32_unmap_page(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t *unmapped_paddr) {
    if (root_pt == 0U) return -1;

    virt_addr_t aligned_vaddr = align_down(vaddr);

    uint32_t vpn1 = (aligned_vaddr >> 22) & 0x3FF;
    uint32_t vpn0 = (aligned_vaddr >> 12) & 0x3FF;

    pt_t* l1_table = (pt_t*)(uintptr_t)root_pt;
    if ((l1_table->entries[vpn1] & RISCV32_PT_V) == 0) return -2;

    if ((l1_table->entries[vpn1] & (RISCV32_PT_R | RISCV32_PT_W | RISCV32_PT_X)) != 0) {
        if (unmapped_paddr) {
            *unmapped_paddr = ((l1_table->entries[vpn1] >> 10) << 12) | (vpn0 << 12);
        }
        return -2;
    }

    pt_t* l0_table = (pt_t*)(uintptr_t)((l1_table->entries[vpn1] >> 10) << 12);

    if ((l0_table->entries[vpn0] & RISCV32_PT_V) == 0) return -2;

    if (unmapped_paddr) {
        *unmapped_paddr = (l0_table->entries[vpn0] >> 10) << 12;
    }

    /* An empty table stays until its address space goes: another CPU can still hold a
     * pointer to it in its walk cache. */
    l0_table->entries[vpn0] = 0;

    return 0;
}

static int riscv32_protect_page(phys_addr_t root_pt, virt_addr_t vaddr, uint32_t new_flags) {
    if (root_pt == 0U) return -1;

    virt_addr_t aligned_vaddr = align_down(vaddr);

    uint32_t vpn1 = (aligned_vaddr >> 22) & 0x3FF;
    uint32_t vpn0 = (aligned_vaddr >> 12) & 0x3FF;

    pt_t* l1_table = (pt_t*)(uintptr_t)root_pt;
    if ((l1_table->entries[vpn1] & RISCV32_PT_V) == 0) return -2;

    if ((l1_table->entries[vpn1] & (RISCV32_PT_R | RISCV32_PT_W | RISCV32_PT_X)) != 0) {
        return -2;
    }

    pt_t* l0_table = (pt_t*)(uintptr_t)((l1_table->entries[vpn1] >> 10) << 12);

    if ((l0_table->entries[vpn0] & RISCV32_PT_V) == 0) return -2;

    uint32_t paddr = (l0_table->entries[vpn0] >> 10) << 12;
    uint32_t pte_flags = flags_to_riscv(new_flags);

    if ((pte_flags & RISCV32_PT_W) && !(pte_flags & RISCV32_PT_R)) {
        return -2;
    }

    l0_table->entries[vpn0] = ((paddr >> 12) << 10) | pte_flags;

    return 0;
}

static int riscv32_query_page(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t *paddr, uint32_t *flags) {
    if (root_pt == 0U) return -1;

    virt_addr_t aligned_vaddr = align_down(vaddr);

    uint32_t vpn1 = (aligned_vaddr >> 22) & 0x3FF;
    uint32_t vpn0 = (aligned_vaddr >> 12) & 0x3FF;

    pt_t* l1_table = (pt_t*)(uintptr_t)root_pt;
    if ((l1_table->entries[vpn1] & RISCV32_PT_V) == 0) return -2;

    if ((l1_table->entries[vpn1] & (RISCV32_PT_R | RISCV32_PT_W | RISCV32_PT_X)) != 0) {
        if (paddr) *paddr = ((l1_table->entries[vpn1] >> 10) << 12) | (vpn0 << 12);
        if (flags) *flags = riscv_to_flags(l1_table->entries[vpn1] & ~RISCV32_PAGE_MASK);
        return 0;
    }

    pt_t* l0_table = (pt_t*)(uintptr_t)((l1_table->entries[vpn1] >> 10) << 12);

    if ((l0_table->entries[vpn0] & RISCV32_PT_V) == 0) return -2;

    if (paddr) *paddr = (l0_table->entries[vpn0] >> 10) << 12;
    if (flags) *flags = riscv_to_flags(l0_table->entries[vpn0] & ~RISCV32_PAGE_MASK);

    return 0;
}

static const hal_pt_caps_t riscv32_pt_caps = {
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
    .supports_ad_bits = true,
    .supports_large_2m = false,
    .supports_large_1g = false,
    .supports_device_memtype = true,
    .supports_writecombine = false,
    .requires_bbm = false,
    .supports_cow_softbit = false,
    .supports_linear_physmap = false,
};

extern hal_tlb_ops_t riscv32_hal_tlb_ops;

hal_pt_ops_t riscv32_hal_pt_ops = {
    .backend_type          = TRANSLATE_BACKEND_MMU,
    .caps                  = &riscv32_pt_caps,
    .create_address_space  = riscv32_create_address_space,
    .destroy_address_space = riscv32_destroy_address_space,
    .prepare_kernel_root   = riscv32_prepare_kernel_root,
    .map_page              = riscv32_map_page,
    .unmap_page            = riscv32_unmap_page,
    .protect_page          = riscv32_protect_page,
    .query_page            = riscv32_query_page,
    .map_range             = NULL,
    .unmap_range           = NULL,
    .protect_range         = NULL,
    .query_mapping         = NULL,
};

void arch_hal_pt_init(void) {
    hal_pt_register_ops(&riscv32_hal_pt_ops, &riscv32_hal_tlb_ops);
}

static void riscv32_tlb_flush_page_local(virt_addr_t vaddr) {
#if !defined(BHARAT_RISCV_PRIV_MODE_M) && !defined(BHARAT_PROFILE_NONE)
    asm volatile(
        "sfence.vma %0\n"
        :: "r"(vaddr) : "memory"
    );
#else
    (void)vaddr;
    __asm__ volatile("fence rw, rw" ::: "memory");
#endif
}

static void riscv32_tlb_flush_all_local(void) {
#if !defined(BHARAT_RISCV_PRIV_MODE_M) && !defined(BHARAT_PROFILE_NONE)
    asm volatile("sfence.vma\n" ::: "memory");
#else
    __asm__ volatile("fence rw, rw" ::: "memory");
#endif
}

static void riscv32_tlb_flush_asid_local(uint16_t asid) {
#if !defined(BHARAT_RISCV_PRIV_MODE_M) && !defined(BHARAT_PROFILE_NONE)
    asm volatile(
        "sfence.vma zero, %0\n"
        :: "r"(asid) : "memory"
    );
#else
    (void)asid;
    __asm__ volatile("fence rw, rw" ::: "memory");
#endif
}


static const hal_tlb_caps_t riscv32_tlb_caps = {
    .supports_page_flush = true,
    .supports_range_flush = false,
    .supports_aspace_flush = true,
    .supports_all_flush = true,
    .supports_remote_targeted_flush = false,
#if defined(BHARAT_RISCV_PRIV_MODE_M)
    .supports_broadcast_flush = false,
#else
    .supports_broadcast_flush = true, /* done by the firmware */
#endif
    .supports_asid_selective_flush = true,
    .supports_lazy_generation_model = false,
};

hal_tlb_ops_t riscv32_hal_tlb_ops = {
    .caps                 = &riscv32_tlb_caps,
    .flush_page_local      = riscv32_tlb_flush_page_local,
    .flush_range_local     = NULL,
    .flush_all_local       = riscv32_tlb_flush_all_local,
    .flush_asid_local      = riscv32_tlb_flush_asid_local,
    .flush_page_remote     = NULL,
    .flush_range_remote    = NULL,
    .flush_all_remote      = NULL,
#if !defined(BHARAT_RISCV_PRIV_MODE_M)
    .flush_page_broadcast  = riscv_tlb_flush_page_broadcast,
    .flush_range_broadcast = riscv_tlb_flush_range_broadcast,
    .flush_all_broadcast   = riscv_tlb_flush_all_broadcast,
    .flush_cpus            = riscv_tlb_flush_cpus,
#endif
};

// Override symbol to avoid redefinition if built alongside others
#if defined(__riscv) && __riscv_xlen == 32 && !defined(BHARAT_PROFILE_MPU_ONLY) && !defined(PROFILE_MPU_ONLY)
const hal_translate_ops_t* hal_translate_ops(void) {
    return &riscv32_translate_ops;
}
#endif

static phys_addr_t riscv32_mpa_make_table(uint32_t level) {
    (void)level;
    return mm_alloc_pt_page();
}

static int riscv32_mpa_map_page(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t paddr, uint32_t flags) {
    return riscv32_map_page(root_pt, vaddr, paddr, flags);
}

static int riscv32_mpa_unmap_page(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t *unmapped_paddr) {
    return riscv32_unmap_page(root_pt, vaddr, unmapped_paddr);
}

static void riscv32_mpa_set_root(phys_addr_t root) {
#if !defined(BHARAT_RISCV_PRIV_MODE_M) && !defined(BHARAT_PROFILE_NONE)
    uint32_t satp = (1u << 31) | ((uint32_t)(root >> 12) & 0x003FFFFFu); // Sv32
    __asm__ volatile("fence rw, rw" ::: "memory"); /* see flush_cpus in hal_tlb.h */
    __asm__ volatile("csrw satp, %0" :: "r"(satp) : "memory");
    __asm__ volatile("sfence.vma zero, zero" ::: "memory");
    __asm__ volatile(".word 0x0000100f" ::: "memory"); /* fence.i, see hal_cpu_publish_code() */
#else
    (void)root;
    __asm__ volatile("fence rw, rw" ::: "memory");
#endif
}

static void riscv32_mpa_flush_tlb_local(virt_addr_t vaddr, uint16_t asid) {
    (void)asid;
    riscv32_tlb_flush_page_local(vaddr);
}

static phys_addr_t riscv32_mpa_get_root(void) {
#if !defined(BHARAT_RISCV_PRIV_MODE_M) && !defined(BHARAT_PROFILE_NONE)
    uint32_t satp;
    __asm__ volatile("csrr %0, satp" : "=r"(satp));
    return ((phys_addr_t)(satp & 0x003FFFFFu)) << 12;
#else
    return 0;
#endif
}

mem_protect_ops_t riscv32_mem_protect_ops = {
    .supported_caps = MPA_CAP_VIRT | MPA_CAP_EXEC_PERM | MPA_CAP_WRITE | MPA_CAP_USER | MPA_CAP_DEVICE,
    .cpu_ops = {
        .make_table = riscv32_mpa_make_table,
        .map_page = riscv32_mpa_map_page,
        .unmap_page = riscv32_mpa_unmap_page,
        .set_root = riscv32_mpa_set_root,
        .flush_tlb_local = riscv32_mpa_flush_tlb_local,
        .get_root = riscv32_mpa_get_root,
    },
    .iommu_ops = {
        .probe = NULL,
    }
};

mem_protect_ops_t *active_mem_protect = &riscv32_mem_protect_ops;
