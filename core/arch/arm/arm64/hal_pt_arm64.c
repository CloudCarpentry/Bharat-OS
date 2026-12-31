#include <hal/hal_mpa.h>
#include <hal/hal_pt.h>
#include <hal/hal_tlb.h>
#include <mm.h>
#include <numa.h>
#include <mm/physmap.h>
#include "hal/hal_memops.h"
#include "hal/hal_discovery.h"
#include "hal/hal_boot.h"
#include "tlb_range.h"
#include <stdbool.h>

// Direct-Map Subsystem Configuration
// For ARM64, the kernel virtual offset (high-half map)
const virt_addr_t g_kernel_virt_offset = 0xFFFF800000000000ULL;
const size_t g_kernel_physmap_size = 0x8000000000ULL; // e.g., 512GB

typedef enum {
    ARM64_KVA_MODE_EARLY_IDENTITY = 0,
    ARM64_KVA_MODE_LINEAR_MAP = 1,
} arm64_kva_mode_t;

typedef struct {
    arm64_kva_mode_t mode;
    phys_addr_t phys_base;
    virt_addr_t virt_base;
    size_t size;
    bool ready;
} arm64_kernel_map_state_t;

static arm64_kernel_map_state_t g_arm64_kernel_map = {
    .mode = ARM64_KVA_MODE_EARLY_IDENTITY,
    .phys_base = 0,
    .virt_base = 0,
    .size = 0,
    .ready = false,
};

// ARM64 Descriptor bits
#define ARM64_PT_VALID       (1ULL << 0)
#define ARM64_PT_TABLE       (1ULL << 1)
#define ARM64_PT_PAGE        (1ULL << 1) // level 3
#define ARM64_PT_BLOCK       (0ULL << 1) // level 0,1,2

// Access permissions
#define ARM64_PT_AP_RW_EL1   (0ULL << 6)
#define ARM64_PT_AP_RW_EL0   (1ULL << 6)
#define ARM64_PT_AP_RO_EL1   (2ULL << 6)
#define ARM64_PT_AP_RO_EL0   (3ULL << 6)

// Memory Attributes (MAIR Index)
#define ARM64_PT_ATTR_IDX(x) (((uint64_t)(x) & 0x7) << 2)
#define MAIR_IDX_NORMAL      0
#define MAIR_IDX_DEVICE      1
#define MAIR_IDX_NOCACHE     2

// Shareability
#define ARM64_PT_NON_SHARE   (0ULL << 8)
#define ARM64_PT_OUTER_SHARE (2ULL << 8)
#define ARM64_PT_INNER_SHARE (3ULL << 8)

// Execution
#define ARM64_PT_UXN         (1ULL << 54)
#define ARM64_PT_PXN         (1ULL << 53)

// Access flag
#define ARM64_PT_AF          (1ULL << 10)

#define ARM64_PAGE_MASK      (0x0000FFFFFFFFF000ULL)
#define ARM64_PMD_BLOCK_SIZE (1ULL << 21)

// Arch-private raw descriptor
typedef uint64_t pte_raw_t;

typedef struct {
    pte_raw_t entries[512];
} pt_t;

static inline void arm64_pt_zero_table(void *tbl, size_t sz) {
    hal_memset(tbl, 0, sz, BH_MEMCTX_F_DEFAULT);
}

/* Above this many pages one full invalidation is cheaper than one per page. */
#define ARM64_TLBI_MAX_PAGES 64U
_Static_assert(ARM64_TLBI_MAX_PAGES <= ARM64_TLB_RANGE_PAGES_MAX, "one range instruction is enough");

/*
 * Every invalidation below reaches all CPUs: the "is" forms are broadcast by the
 * hardware and "dsb ish" waits until each CPU has finished, so no interrupt or
 * message is needed. The first barrier makes the table update visible to the
 * other CPUs' table walkers before the old translation is dropped.
 */
static void arm64_tlbi_page(virt_addr_t vaddr) {
    /* Bits 43:0 carry the page number. The rest are an ASID, unused by the "all
     * ASIDs" form, and a table level hint that must be zero. */
    uint64_t arg = (vaddr >> 12) & ((1ULL << 44) - 1U);
    asm volatile(
        "dsb ishst\n"
        "tlbi vaae1is, %0\n"
        "dsb ish\n"
        "isb\n"
        :: "r"(arg) : "memory"
    );
}

static void arm64_tlbi_all(void) {
    asm volatile(
        "dsb ishst\n"
        "tlbi vmalle1is\n"
        "dsb ish\n"
        "isb\n"
        ::: "memory"
    );
}

/* FEAT_TLBIRANGE, of the CPU that runs this */
static bool arm64_has_tlb_range(void) {
    uint64_t isar0;
    asm volatile("mrs %0, id_aa64isar0_el1" : "=r"(isar0));
    return ((isar0 >> 56) & 0xFU) >= 2U;
}

/* With one wait for all pages, because "dsb ish" stops until every CPU has answered. */
static void arm64_tlbi_pages(virt_addr_t first, size_t count) {
    if (count > ARM64_TLBI_MAX_PAGES) {
        arm64_tlbi_all();
        return;
    }
    asm volatile("dsb ishst" ::: "memory");
    if (count > 1U && arm64_has_tlb_range()) {
        const uint32_t pages = (uint32_t)count & ~1U;
        /* tlbi rvaae1is, which not every assembler setting knows */
        asm volatile("sys #0, c8, c2, #3, %0" :: "r"(arm64_tlb_range_operand(first, pages)) : "memory");
        first += (virt_addr_t)pages * PAGE_SIZE;
        count -= pages;
    }
    for (; count != 0U; --count, first += PAGE_SIZE) {
        const uint64_t arg = (first >> 12) & ((1ULL << 44) - 1U);
        asm volatile("tlbi vaae1is, %0" :: "r"(arg) : "memory");
    }
    asm volatile("dsb ish\n isb" ::: "memory");
}

/* Other CPUs may walk the tables at any time, so a new table must be filled in
 * before it can be reached. */
static void arm64_pt_publish(pte_raw_t *entry, pte_raw_t value) {
    asm volatile("dmb ishst" ::: "memory");
    __atomic_store_n(entry, value, __ATOMIC_RELAXED);
}

static phys_addr_t arm64_pt_split_block(uint64_t block, uint64_t child_size,
                                        bool child_is_page) {
    phys_addr_t child_pa = mm_alloc_pt_page();
    if (child_pa == 0U) {
        return 0U;
    }

    pt_t *child = (pt_t *)physmap_phys_to_virt(child_pa);
    uint64_t block_size = child_size * 512U;
    uint64_t base = (block & ARM64_PAGE_MASK) & ~(block_size - 1U);
    uint64_t attributes = block & ~ARM64_PAGE_MASK;

    arm64_pt_zero_table(child, sizeof(*child));
    for (uint64_t i = 0; i < 512U; ++i) {
        child->entries[i] = (base + (i * child_size)) | attributes;
        if (child_is_page) {
            child->entries[i] |= ARM64_PT_PAGE;
        }
    }
    return child_pa;
}

/* Keeps the upper bits: they select the kernel half and are part of the address
 * that a TLB invalidation names. */
static virt_addr_t align_down(virt_addr_t value) {
    return value & ~(virt_addr_t)(PAGE_SIZE - 1U);
}

static uint64_t flags_to_arm64(uint32_t flags) {
    uint64_t pte_flags = ARM64_PT_VALID | ARM64_PT_PAGE | ARM64_PT_AF | ARM64_PT_INNER_SHARE;

    // Permissions
    if (flags & HAL_PT_FLAG_USER) {
        if (flags & HAL_PT_FLAG_WRITE) {
            pte_flags |= ARM64_PT_AP_RW_EL0;
        } else {
            pte_flags |= ARM64_PT_AP_RO_EL0;
        }
        if (!(flags & HAL_PT_FLAG_EXEC)) {
            pte_flags |= ARM64_PT_UXN; // UXN if not executable
        }
        // PXN is generally set for user pages to prevent kernel from executing them (Privileged eXecute Never)
        pte_flags |= ARM64_PT_PXN;
    } else {
        if (flags & HAL_PT_FLAG_WRITE) {
            pte_flags |= ARM64_PT_AP_RW_EL1;
        } else {
            pte_flags |= ARM64_PT_AP_RO_EL1;
        }
        if (!(flags & HAL_PT_FLAG_EXEC)) {
            pte_flags |= ARM64_PT_PXN;
        }
        pte_flags |= ARM64_PT_UXN; // UXN set for kernel pages
    }

    // Memory Attributes (MAIR Index)
    if (flags & HAL_PT_FLAG_DEVICE) {
        pte_flags |= ARM64_PT_ATTR_IDX(MAIR_IDX_DEVICE);
        pte_flags &= ~ARM64_PT_INNER_SHARE;
        pte_flags |= ARM64_PT_OUTER_SHARE; // Device memory is usually outer shareable
    } else if (flags & HAL_PT_FLAG_NOCACHE) {
        pte_flags |= ARM64_PT_ATTR_IDX(MAIR_IDX_NOCACHE);
    } else {
        pte_flags |= ARM64_PT_ATTR_IDX(MAIR_IDX_NORMAL);
    }

    return pte_flags;
}

static uint32_t arm64_to_flags(uint64_t pte_flags) {
    uint32_t flags = HAL_PT_FLAG_READ;

    uint64_t ap = (pte_flags >> 6) & 0x3;
    if (ap == 1 || ap == 3) {
        flags |= HAL_PT_FLAG_USER;
    }

    if (ap == 0 || ap == 1) {
        flags |= HAL_PT_FLAG_WRITE;
    }

    if (flags & HAL_PT_FLAG_USER) {
        if (!(pte_flags & ARM64_PT_UXN)) flags |= HAL_PT_FLAG_EXEC;
    } else {
        if (!(pte_flags & ARM64_PT_PXN)) flags |= HAL_PT_FLAG_EXEC;
    }

    uint64_t attr_idx = (pte_flags >> 2) & 0x7;
    if (attr_idx == MAIR_IDX_DEVICE) {
        flags |= HAL_PT_FLAG_DEVICE;
    } else if (attr_idx == MAIR_IDX_NOCACHE) {
        flags |= HAL_PT_FLAG_NOCACHE;
    }

    return flags;
}

static phys_addr_t arm64_pt_create_address_space(phys_addr_t kernel_root_table) {
    phys_addr_t root = mm_alloc_pt_page();
    if (root == 0U) {
        return 0;
    }

    pt_t* pgd = (pt_t*)physmap_phys_to_virt(root);
    arm64_pt_zero_table(pgd, sizeof(*pgd));

    // On arm64, kernel executes at low addresses (0x40000000), covered by entry 0.
    // Entry 0 contains 1GB block mappings that cannot be subdivided.

    // Strategy:
    // - Kernel space (first creation): Copy entry 0 + entries 256-511
    // - User domains: Copy ONLY entries 256-511, leave entry 0 empty for user mappings

    // User domains don't execute kernel code at low addresses, so they don't need
    // entry 0. This allows them to create their own fine-grained mappings in the
    // 0-512GB range without conflicting with kernel's 1GB blocks.
    if (kernel_root_table != 0U) {
        pt_t* kernel_pgd = (pt_t*)physmap_phys_to_virt(kernel_root_table);
        
        // User roots retain the kernel's privileged low-half mappings because
        // the kernel currently executes there after TTBR0 switches.  Split the
        // first inherited 1 GiB block into 2 MiB blocks so user mappings can be
        // refined without dropping unrelated privileged MMIO (notably the
        // runtime console).  EL0 cannot access the inherited AP_EL1 mappings.
        phys_addr_t user_pud_pa = mm_alloc_pt_page();
        if (user_pud_pa) {
            pt_t* user_pud = (pt_t*)physmap_phys_to_virt(user_pud_pa);
            arm64_pt_zero_table(user_pud, sizeof(*user_pud));
            
            if (kernel_pgd->entries[0] & ARM64_PT_VALID) {
                pt_t* kernel_pud = (pt_t*)physmap_phys_to_virt(kernel_pgd->entries[0] & ARM64_PAGE_MASK);
                user_pud->entries[0] = kernel_pud->entries[0];
                if ((user_pud->entries[0] & ARM64_PT_TABLE) == 0U) {
                    phys_addr_t user_pmd_pa = arm64_pt_split_block(
                        user_pud->entries[0], ARM64_PMD_BLOCK_SIZE, false);
                    if (user_pmd_pa == 0U) {
                        mm_free_pt_page(user_pud_pa);
                        mm_free_pt_page(root);
                        return 0U;
                    }
                    user_pud->entries[0] = user_pmd_pa | ARM64_PT_VALID | ARM64_PT_TABLE;
                }
                for (int i = 1; i < 512; i++) {
                    user_pud->entries[i] = kernel_pud->entries[i];
                }
            }
            pgd->entries[0] = user_pud_pa | ARM64_PT_VALID | ARM64_PT_TABLE;
        }
        
        // Always copy kernel half (256-511) for high canonical kernel mappings
        for(int i = 256; i < 512; i++) {
            pgd->entries[i] = kernel_pgd->entries[i];
        }
    } else {
        // Bootstrap the initial kernel root with a 1GB block identity map
        // to cover QEMU's default physical layout.
        // PGD -> PUD
        phys_addr_t pud_pa = mm_alloc_pt_page();
        if (pud_pa) {
            pt_t* pud = (pt_t*)physmap_phys_to_virt(pud_pa);
            arm64_pt_zero_table(pud, sizeof(*pud));

            // Map 0x00000000 - 0x3FFFFFFF as Device memory (1GB Block)
            uint64_t dev_flags = ARM64_PT_VALID | ARM64_PT_BLOCK | ARM64_PT_AF;
            dev_flags |= ARM64_PT_AP_RW_EL1 | ARM64_PT_PXN | ARM64_PT_UXN;
            dev_flags |= ARM64_PT_ATTR_IDX(MAIR_IDX_DEVICE) | ARM64_PT_OUTER_SHARE;
            pud->entries[0] = 0x00000000ULL | dev_flags;

            // Map 0x40000000 - 0x7FFFFFFF as Normal memory (1GB Block)
            uint64_t ram_flags = ARM64_PT_VALID | ARM64_PT_BLOCK | ARM64_PT_AF;
            ram_flags |= ARM64_PT_AP_RW_EL1; // Executable kernel
            ram_flags |= ARM64_PT_ATTR_IDX(MAIR_IDX_NORMAL) | ARM64_PT_INNER_SHARE;
            pud->entries[1] = 0x40000000ULL | ram_flags;

            // Map 0x80000000 - 0xBFFFFFFF as Normal memory (1GB Block)
            pud->entries[2] = 0x80000000ULL | ram_flags;

            // Map 0xC0000000 - 0xFFFFFFFF as Normal memory (1GB Block)
            pud->entries[3] = 0xC0000000ULL | ram_flags;

            // Link PUD into PGD at index 0 (covers 0x0 to 0x7FFFFFFFFF)
            pgd->entries[0] = pud_pa | ARM64_PT_VALID | ARM64_PT_TABLE;
        }
    }

    return root;
}

static void arm64_pt_destroy_recursive(phys_addr_t table, int level) {
    if (!table) return;

    if (level > 1) {
        pt_t* pt = (pt_t*)physmap_phys_to_virt(table);
        // Free only user space (entries 0-255 at PGD level, 0-511 at other levels)
        int max_idx = (level == 4) ? 256 : 512;
        for (int i = 0; i < max_idx; i++) {
            if (pt->entries[i] & ARM64_PT_VALID) {
                // If it's a block descriptor at level 1 or 2, don't recurse
                if ((level == 3 || level == 2) && ((pt->entries[i] & 2) == 0)) {
                    continue;
                }
                arm64_pt_destroy_recursive(pt->entries[i] & ARM64_PAGE_MASK, level - 1);
            }
        }
    }
    mm_free_pt_page(table);
}

static void arm64_pt_destroy_address_space(phys_addr_t root_pt) {
    if (root_pt) {
        arm64_pt_destroy_recursive(root_pt, 4);
    }
}

static int arm64_pt_map_4k(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t paddr, uint32_t flags) {
    if (root_pt == 0U || paddr == 0U) return -1;

    virt_addr_t aligned_vaddr = align_down(vaddr);
    phys_addr_t aligned_paddr = paddr & ARM64_PAGE_MASK;

    /* Canonical VA check for 48-bit address space.
     * Bits [63:48] must all be 0 (user/lower) or all be 1 (kernel/upper).
     * Equivalently, a signed arithmetic right-shift by 47 must yield either
     * 0 (lower-canonical) or -1 (upper-canonical); any other result means
     * the address falls in the non-canonical hole and the CPU would fault. */
    int64_t signed_va = (int64_t)aligned_vaddr;
    if ((signed_va >> 47) != 0 && (signed_va >> 47) != -1LL) {
        return -1; /* non-canonical address */
    }

    uint64_t pgd_idx = (aligned_vaddr >> 39) & 0x1FF;
    uint64_t pud_idx = (aligned_vaddr >> 30) & 0x1FF;
    uint64_t pmd_idx = (aligned_vaddr >> 21) & 0x1FF;
    uint64_t pte_idx = (aligned_vaddr >> 12) & 0x1FF;

    pt_t* pgd = (pt_t*)physmap_phys_to_virt(root_pt);

    uint64_t table_flags = ARM64_PT_VALID | ARM64_PT_TABLE; // Intermediate tables

    if ((pgd->entries[pgd_idx] & ARM64_PT_VALID) == 0) {
        phys_addr_t new_pud = mm_alloc_pt_page();
        if (!new_pud) return -2;
        pt_t* pud_ptr = (pt_t*)physmap_phys_to_virt(new_pud);
        arm64_pt_zero_table(pud_ptr, sizeof(*pud_ptr));
        arm64_pt_publish(&pgd->entries[pgd_idx], new_pud | table_flags);
    }

    pt_t* pud = (pt_t*)physmap_phys_to_virt(pgd->entries[pgd_idx] & ARM64_PAGE_MASK);
    if ((pud->entries[pud_idx] & ARM64_PT_VALID) == 0) {
        phys_addr_t new_pmd = mm_alloc_pt_page();
        if (!new_pmd) return -2;
        pt_t* pmd_ptr = (pt_t*)physmap_phys_to_virt(new_pmd);
        arm64_pt_zero_table(pmd_ptr, sizeof(*pmd_ptr));
        arm64_pt_publish(&pud->entries[pud_idx], new_pmd | table_flags);
    } else if ((pud->entries[pud_idx] & ARM64_PT_TABLE) == 0U) {
        phys_addr_t new_pmd = arm64_pt_split_block(
            pud->entries[pud_idx], ARM64_PMD_BLOCK_SIZE, false);
        if (new_pmd == 0U) return -2;
        /* The kernel may be running from this block, so it cannot be unmapped
         * first. The new table translates every address as before. */
        arm64_pt_publish(&pud->entries[pud_idx], new_pmd | table_flags);
        arm64_tlbi_all();
    }

    pt_t* pmd = (pt_t*)physmap_phys_to_virt(pud->entries[pud_idx] & ARM64_PAGE_MASK);
    if ((pmd->entries[pmd_idx] & ARM64_PT_VALID) == 0) {
        phys_addr_t new_pte = mm_alloc_pt_page();
        if (!new_pte) return -2;
        pt_t* pte_ptr = (pt_t*)physmap_phys_to_virt(new_pte);
        arm64_pt_zero_table(pte_ptr, sizeof(*pte_ptr));
        arm64_pt_publish(&pmd->entries[pmd_idx], new_pte | table_flags);
    } else if ((pmd->entries[pmd_idx] & ARM64_PT_TABLE) == 0U) {
        phys_addr_t new_pte = arm64_pt_split_block(
            pmd->entries[pmd_idx], 4096U, true);
        if (new_pte == 0U) return -2;
        arm64_pt_publish(&pmd->entries[pmd_idx], new_pte | table_flags);
        arm64_tlbi_all();
    }

    pt_t* pte = (pt_t*)physmap_phys_to_virt(pmd->entries[pmd_idx] & ARM64_PAGE_MASK);

    pte_raw_t new_entry = aligned_paddr | flags_to_arm64(flags);
    pte_raw_t old_entry = pte->entries[pte_idx];
    if ((old_entry & ARM64_PT_VALID) != 0U && old_entry != new_entry) {
        /* Two CPUs must never hold different translations for one address. */
        arm64_pt_publish(&pte->entries[pte_idx], 0U);
        arm64_tlbi_page(aligned_vaddr);
    }
    arm64_pt_publish(&pte->entries[pte_idx], new_entry);
    asm volatile("dsb ishst\n isb" ::: "memory");

    return 0;
}

/* The entry that translates vaddr, or NULL. *span is the size that it maps: PAGE_SIZE, or more
 * for a block of the kernel. A block has no table below it. */
static pte_raw_t *arm64_pt_find(phys_addr_t root_pt, virt_addr_t vaddr, uint64_t *span) {
    pt_t *table = (pt_t *)physmap_phys_to_virt(root_pt);
    for (uint32_t shift = 39U;; shift -= 9U) {
        pte_raw_t *entry = &table->entries[(vaddr >> shift) & 0x1FFU];
        const pte_raw_t value = *(volatile pte_raw_t *)entry;
        if ((value & ARM64_PT_VALID) == 0U) return NULL;
        if (shift == 12U || (value & ARM64_PT_TABLE) == 0U) {
            *span = 1ULL << shift;
            return entry;
        }
        table = (pt_t *)physmap_phys_to_virt(value & ARM64_PAGE_MASK);
    }
}

static int arm64_pt_unmap_4k(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t *unmapped_paddr) {
    if (root_pt == 0U) return -1;

    virt_addr_t aligned_vaddr = align_down(vaddr);

    uint64_t span = 0U;
    pte_raw_t *pte = arm64_pt_find(root_pt, aligned_vaddr, &span);
    if (!pte || span != PAGE_SIZE) return -2;

    if (unmapped_paddr) {
        *unmapped_paddr = *pte & ARM64_PAGE_MASK;
    }

    /* An empty table stays until its address space goes: another CPU may be reading it, see
     * demand_page_is_present(). No CPU can reach the page once this returns. */
    arm64_pt_publish(pte, 0U);
    arm64_tlbi_page(aligned_vaddr);

    return 0;
}

/* All or nothing, so that the caller knows what is still mapped. */
static int arm64_pt_unmap_range(phys_addr_t root_pt, virt_addr_t vaddr, size_t size) {
    if (root_pt == 0U) return -1;
    uint64_t span = 0U;
    for (size_t off = 0U; off < size; off += PAGE_SIZE) {
        if (!arm64_pt_find(root_pt, vaddr + off, &span) || span != PAGE_SIZE) return -2;
    }
    for (size_t off = 0U; off < size; off += PAGE_SIZE)
        arm64_pt_publish(arm64_pt_find(root_pt, vaddr + off, &span), 0U);
    arm64_tlbi_pages(vaddr, size / PAGE_SIZE);
    return 0;
}

static int arm64_pt_protect_4k(phys_addr_t root_pt, virt_addr_t vaddr, uint32_t new_flags) {
    if (root_pt == 0U) return -1;

    virt_addr_t aligned_vaddr = align_down(vaddr);

    uint64_t span = 0U;
    pte_raw_t *pte = arm64_pt_find(root_pt, aligned_vaddr, &span);
    if (!pte || span != PAGE_SIZE) return -2;

    uint64_t paddr = *pte & ARM64_PAGE_MASK;
    uint64_t pte_flags = flags_to_arm64(new_flags);

    arm64_pt_publish(pte, 0U);
    arm64_tlbi_page(aligned_vaddr);
    arm64_pt_publish(pte, paddr | pte_flags);
    asm volatile("dsb ishst\n isb" ::: "memory");

    return 0;
}

static int arm64_pt_query_page(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t *paddr, uint32_t *flags) {
    if (root_pt == 0U) return -1;

    virt_addr_t aligned_vaddr = align_down(vaddr);

    uint64_t span = 0U;
    pte_raw_t *entry = arm64_pt_find(root_pt, aligned_vaddr, &span);
    if (!entry) return -2;
    const pte_raw_t pte = *(volatile pte_raw_t *)entry;
    if ((pte & ARM64_PT_VALID) == 0U) return -2;

    if (paddr) *paddr = (pte & ARM64_PAGE_MASK) + (aligned_vaddr & (span - 1U));
    if (flags) *flags = arm64_to_flags(pte & ~ARM64_PAGE_MASK);

    return 0;
}

static int arm64_pt_map_page(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t paddr, uint32_t flags) {
    return arm64_pt_map_4k(root_pt, vaddr, paddr, flags);
}

static int arm64_pt_unmap_page(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t *unmapped_paddr) {
    return arm64_pt_unmap_4k(root_pt, vaddr, unmapped_paddr);
}

static int arm64_pt_protect_page(phys_addr_t root_pt, virt_addr_t vaddr, uint32_t new_flags) {
    return arm64_pt_protect_4k(root_pt, vaddr, new_flags);
}

static int arm64_pt_query_mapping(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t *paddr, size_t *mapped_size, uint32_t *flags) {
    int rc = arm64_pt_query_page(root_pt, vaddr, paddr, flags);
    if (rc != 0) return rc;
    if (mapped_size) *mapped_size = PAGE_SIZE;
    return 0;
}

void arm64_init_hardening(void) {
    uint64_t sctlr;
    asm volatile("mrs %0, sctlr_el1" : "=r"(sctlr));
    // PAN (Privileged Access Never) is typically bit 23 in SCTLR_EL1 (if ARMv8.1)
    // For older cores, this might do nothing or trigger undef if PAN is not supported,
    // so we need to read ID_AA64MMFR1_EL1 to check if PAN is supported.
    uint64_t mmfr1;
    asm volatile("mrs %0, id_aa64mmfr1_el1" : "=r"(mmfr1));
    if ((mmfr1 >> 20) & 0xF) { // PAN supported
        // asm volatile("msr pan, #1"); // Turn on PAN
    }
}

static translate_backend_kind_t arm64_backend_type(void) { return TRANSLATE_BACKEND_MMU; }
static translate_exec_class_t arm64_exec_class(void) { return TRANSLATE_EXEC_MMU_FULL; }

static bool arm64_pa_in_early_identity_window(phys_addr_t pa) {
    return pa < g_kernel_virt_offset;
}

static bool arm64_pa_in_linear_map_range(phys_addr_t pa) {
    if (pa < g_arm64_kernel_map.phys_base) {
        return false;
    }
    size_t delta = (size_t)(pa - g_arm64_kernel_map.phys_base);
    return delta < g_arm64_kernel_map.size;
}

static bool arm64_va_is_early_identity(virt_addr_t va) {
    return va < g_kernel_virt_offset;
}

static bool arm64_va_is_linear_map(virt_addr_t va) {
    if (va < g_arm64_kernel_map.virt_base) {
        return false;
    }
    size_t delta = (size_t)(va - g_arm64_kernel_map.virt_base);
    return delta < g_arm64_kernel_map.size;
}

void arm64_set_kernel_linear_map_state(phys_addr_t phys_base, size_t size, bool enabled) {
    if (!enabled || size == 0) {
        g_arm64_kernel_map.mode = ARM64_KVA_MODE_EARLY_IDENTITY;
        g_arm64_kernel_map.phys_base = 0;
        g_arm64_kernel_map.virt_base = 0;
        g_arm64_kernel_map.size = 0;
        g_arm64_kernel_map.ready = false;
        return;
    }

    g_arm64_kernel_map.mode = ARM64_KVA_MODE_LINEAR_MAP;
    g_arm64_kernel_map.phys_base = phys_base;
    g_arm64_kernel_map.virt_base = g_kernel_virt_offset + phys_base;
    g_arm64_kernel_map.size = size;
    g_arm64_kernel_map.ready = true;
}

static void* arm64_phys_to_virt(phys_addr_t phys) {
    switch (g_arm64_kernel_map.mode) {
    case ARM64_KVA_MODE_EARLY_IDENTITY:
        if (!arm64_pa_in_early_identity_window(phys)) {
            return NULL;
        }
        return (void*)(uintptr_t)phys;

    case ARM64_KVA_MODE_LINEAR_MAP:
        if (!g_arm64_kernel_map.ready) {
            return NULL;
        }
        if (!arm64_pa_in_linear_map_range(phys)) {
            return NULL;
        }
        size_t delta = (size_t)(phys - g_arm64_kernel_map.phys_base);
        return (void*)(uintptr_t)(g_arm64_kernel_map.virt_base + delta);

    default:
        return NULL;
    }
}

static phys_addr_t arm64_virt_to_phys(const void* virt) {
    uintptr_t va = (uintptr_t)virt;

    switch (g_arm64_kernel_map.mode) {
    case ARM64_KVA_MODE_EARLY_IDENTITY:
        if (!arm64_va_is_early_identity((virt_addr_t)va)) {
            return 0;
        }
        return (phys_addr_t)va;

    case ARM64_KVA_MODE_LINEAR_MAP:
        if (!g_arm64_kernel_map.ready) {
            return 0;
        }
        if (!arm64_va_is_linear_map((virt_addr_t)va)) {
            return 0;
        }
        size_t delta = (size_t)(va - g_arm64_kernel_map.virt_base);
        return g_arm64_kernel_map.phys_base + delta;

    default:
        return 0;
    }
}

static bool arm64_has_linear_physmap(void) {
    return g_arm64_kernel_map.mode == ARM64_KVA_MODE_LINEAR_MAP &&
           g_arm64_kernel_map.ready &&
           g_arm64_kernel_map.size != 0;
}
static phys_addr_t arm64_linear_physmap_base(void) {
    if (g_arm64_kernel_map.mode == ARM64_KVA_MODE_LINEAR_MAP) {
        return g_arm64_kernel_map.virt_base;
    }
    return 0;
}
static phys_addr_t arm64_linear_physmap_limit(void) {
    if (g_arm64_kernel_map.mode == ARM64_KVA_MODE_LINEAR_MAP) {
        return g_arm64_kernel_map.virt_base + g_arm64_kernel_map.size;
    }
    return 0;
}

static const hal_translate_ops_t arm64_translate_ops = {
    .backend_type = arm64_backend_type,
    .exec_class = arm64_exec_class,
    .phys_to_virt = arm64_phys_to_virt,
    .virt_to_phys = arm64_virt_to_phys,
    .has_linear_physmap = arm64_has_linear_physmap,
    .linear_physmap_base = arm64_linear_physmap_base,
    .linear_physmap_limit = arm64_linear_physmap_limit,
};

#if !defined(BHARAT_PROFILE_MPU_ONLY) && !defined(PROFILE_MPU_ONLY)
const hal_translate_ops_t* hal_translate_ops(void) {
    return &arm64_translate_ops;
}
#endif

static const hal_pt_caps_t arm64_pt_caps = {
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
    .supports_large_2m = true,
    .supports_large_1g = false,
    .supports_device_memtype = true,
    .supports_writecombine = false,
    .requires_bbm = true,
    .supports_cow_softbit = true,
    .supports_linear_physmap = true,
};

extern hal_tlb_ops_t arm64_hal_tlb_ops;

/* The bootstrap root identity-maps 0-4 GiB. PCI configuration space can sit higher and is
 * reached by physical address while the MMU is off, so its 1 GiB blocks are mapped as device
 * memory. False if it is outside the single PUD table that covers PGD entry 0. */
static bool arm64_map_pci_config_space(phys_addr_t root) {
    pt_t *pgd = (pt_t *)physmap_phys_to_virt(root);
    if (!pgd || (pgd->entries[0] & ARM64_PT_VALID) == 0U) {
        return false;
    }
    pt_t *pud = (pt_t *)physmap_phys_to_virt(pgd->entries[0] & ARM64_PAGE_MASK);
    const system_discovery_t *disc = hal_get_system_discovery();
    for (uint32_t i = 0; disc && i < disc->pci_host_count; ++i) {
        uint64_t base = disc->pci_hosts[i].ecam_base;
        uint64_t size = disc->pci_hosts[i].ecam_size;
        if (base == 0U || size == 0U) {
            continue;
        }
        uint64_t last = base + size - 1U;
        if (last < base || (last >> 39) != 0U) {
            return false;
        }
        for (uint64_t idx = base >> 30; idx <= (last >> 30); ++idx) {
            if ((pud->entries[idx] & ARM64_PT_VALID) == 0U) {
                pud->entries[idx] = (idx << 30) | ARM64_PT_VALID | ARM64_PT_BLOCK | ARM64_PT_AF |
                                    ARM64_PT_AP_RW_EL1 | ARM64_PT_PXN | ARM64_PT_UXN |
                                    ARM64_PT_ATTR_IDX(MAIR_IDX_DEVICE) | ARM64_PT_OUTER_SHARE;
            }
        }
    }
    __asm__ volatile("dsb sy" ::: "memory");
    return true;
}

/* Before any program: each one inherits a copy of these mappings, and the kernel uses
 * devices while a program's tables are active. */
static int arm64_prepare_kernel_root(phys_addr_t root_pt) {
    (void)arm64_map_pci_config_space(root_pt);
    return 0;
}

hal_pt_ops_t arm64_hal_pt_ops = {
    .backend_type          = TRANSLATE_BACKEND_MMU,
    .caps                  = &arm64_pt_caps,
    .create_address_space  = arm64_pt_create_address_space,
    .prepare_kernel_root   = arm64_prepare_kernel_root,
    .destroy_address_space = arm64_pt_destroy_address_space,
    .map_page              = arm64_pt_map_page,
    .unmap_page            = arm64_pt_unmap_page,
    .protect_page          = arm64_pt_protect_page,
    .query_page            = arm64_pt_query_page,
    .map_range             = NULL,
    .unmap_range           = arm64_pt_unmap_range,
    .protect_range         = NULL,
    .query_mapping         = arm64_pt_query_mapping,
};

void arch_hal_pt_init(void) {
    hal_pt_register_ops(&arm64_hal_pt_ops, &arm64_hal_tlb_ops);
}

static const hal_tlb_caps_t arm64_tlb_caps = {
    .supports_page_flush = true,
    .supports_range_flush = true,
    .supports_aspace_flush = true,
    .supports_all_flush = true,
    .supports_remote_targeted_flush = false,
    .supports_broadcast_flush = true,
    .supports_asid_selective_flush = true,
    .supports_lazy_generation_model = false,
    .page_changes_reach_all_cpus = true,
};

static void arm64_tlb_flush_range(virt_addr_t start, size_t len) {
    if (len == 0U) {
        return;
    }
    virt_addr_t first = align_down(start);
    arm64_tlbi_pages(first, (align_down(start + len - 1U) - first) / PAGE_SIZE + 1U);
}

/* TTBR0 is loaded without an ASID, so every entry carries ASID 0 and one address
 * space cannot be selected. */
static void arm64_tlb_flush_asid_local(uint16_t asid) {
    (void)asid;
    arm64_tlbi_all();
}

static void arm64_tlb_flush_page_remote(uint16_t target_core, uint16_t asid, virt_addr_t vaddr) {
    (void)target_core;
    (void)asid;
    (void)vaddr;
    // Not used: supports_broadcast_flush selects the broadcast operations
}

static void arm64_tlb_flush_all_remote(uint16_t target_core, uint16_t asid) {
    (void)target_core;
    (void)asid;
}

static kstatus_t arm64_tlb_flush_page_broadcast(uint16_t asid, virt_addr_t vaddr) {
    (void)asid;
    arm64_tlbi_page(vaddr);
    return K_OK;
}

static kstatus_t arm64_tlb_flush_range_broadcast(uint16_t asid, virt_addr_t start, size_t len) {
    (void)asid;
    arm64_tlb_flush_range(start, len);
    return K_OK;
}

static kstatus_t arm64_tlb_flush_all_broadcast(uint16_t asid) {
    (void)asid;
    arm64_tlbi_all();
    return K_OK;
}

hal_tlb_ops_t arm64_hal_tlb_ops = {
    .caps                 = &arm64_tlb_caps,
    .flush_page_local      = arm64_tlbi_page,
    .flush_range_local     = arm64_tlb_flush_range,
    .flush_all_local       = arm64_tlbi_all,
    .flush_asid_local      = arm64_tlb_flush_asid_local,
    .flush_page_remote     = arm64_tlb_flush_page_remote,
    .flush_all_remote      = arm64_tlb_flush_all_remote,
    .flush_page_broadcast  = arm64_tlb_flush_page_broadcast,
    .flush_range_broadcast = arm64_tlb_flush_range_broadcast,
    .flush_all_broadcast   = arm64_tlb_flush_all_broadcast,
};

// Implement the specific functions from mem_protect_cpu_ops

static phys_addr_t arm64_mpa_make_table(uint32_t level) {
    (void)level;
    // Just map to the page allocator like the original pt did
    phys_addr_t pt = mm_alloc_pt_page();
    if (pt) {
        pt_t* ptr = (pt_t*)physmap_phys_to_virt(pt);
        for(int i = 0; i < 512; i++) ptr->entries[i] = 0;
    }
    return pt;
}

static int arm64_mpa_map_page(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t paddr, uint32_t flags) {
    uint32_t hal_flags = HAL_PT_FLAG_READ;
    if (flags & MPA_CAP_EXEC_PERM) hal_flags |= HAL_PT_FLAG_EXEC;
    if (flags & MPA_CAP_USER) hal_flags |= HAL_PT_FLAG_USER;
    if (flags & MPA_CAP_GLOBAL) hal_flags |= HAL_PT_FLAG_GLOBAL;
    if (flags & MPA_CAP_DEVICE) hal_flags |= HAL_PT_FLAG_DEVICE;
    if (flags & MPA_CAP_WRITE) hal_flags |= HAL_PT_FLAG_WRITE;

    return arm64_pt_map_4k(root_pt, vaddr, paddr, hal_flags);
}

static int arm64_mpa_unmap_page(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t *unmapped_paddr) {
    return arm64_pt_unmap_4k(root_pt, vaddr, unmapped_paddr);
}

static void arm64_mpa_set_root(phys_addr_t root) {
    // TCR_EL1: T0SZ=16, T1SZ=16 (48-bit VA), TG0=0 (4KB), TG1=2 (4KB), IPS=2 (40-bit PA)
    uint64_t tcr = (16ULL << 0) | (16ULL << 16) | (3ULL << 12) | (3ULL << 28) |
                   (1ULL << 10) | (1ULL << 26) | (1ULL << 8) | (1ULL << 24) |
                   (0ULL << 14) | (2ULL << 30) | (2ULL << 32);
    
    // MAIR_EL1: Attr0=Normal, Attr1=Device-nGnRE, Attr2=Device-nGnRnE
    uint64_t mair = (0xFFLL << 0) | (0x04LL << 8) | (0x00LL << 16);

    extern phys_addr_t vmm_get_kernel_root(void);
    phys_addr_t kroot = vmm_get_kernel_root();
    if (kroot == 0) {
        kroot = root;
    }

    asm volatile(
        "msr mair_el1, %1\n"
        "msr tcr_el1, %2\n"
        "msr ttbr0_el1, %0\n"
        "msr ttbr1_el1, %3\n"
        "isb\n"
        "tlbi vmalle1\n"
        "dsb sy\n"
        "isb\n"
        "mrs x0, sctlr_el1\n"
        "bic x0, x0, #2\n"   /* Clear A (alignment check trap) for kernel EL1 */
        "orr x0, x0, #1\n"
        /* UCT and UCI: programs look up the size of cache lines and maintain them for code that
         * they write, as Linux lets them. The C library and compilers count on it. */
        "orr x0, x0, #(1 << 15)\n"
        "orr x0, x0, #(1 << 26)\n"
        "msr sctlr_el1, x0\n"
        "isb\n"
        :
        : "r"(root), "r"(mair), "r"(tcr), "r"(kroot)
        : "x0", "memory"
    );
}

static void arm64_mpa_flush_tlb_local(virt_addr_t vaddr, uint16_t asid) {
    (void)asid;
    arm64_tlbi_page(vaddr);
}

static phys_addr_t arm64_mpa_get_root(void) {
    uint64_t sctlr;
    phys_addr_t ttbr;

    /*
     * When MMU is disabled (SCTLR_EL1.M == 0), TTBR values are not an
     * authoritative active translation root for VMM bootstrap.
     */
    __asm__ volatile("mrs %0, sctlr_el1" : "=r"(sctlr));
    if ((sctlr & 1ULL) == 0ULL) {
        return 0U;
    }

    __asm__ volatile("mrs %0, ttbr1_el1" : "=r"(ttbr));
    ttbr &= ~(0xFFFULL);
    if (ttbr != 0U) {
        return ttbr;
    }

    __asm__ volatile("mrs %0, ttbr0_el1" : "=r"(ttbr));
    return ttbr & ~(0xFFFULL);
}

uint64_t arm64_activate_kernel_root(void) {
    phys_addr_t active = arm64_mpa_get_root();
    if (active != 0U) {
        return active;
    }

    extern phys_addr_t vmm_get_kernel_root(void);
    phys_addr_t root = vmm_get_kernel_root();
    if (root == 0U) {
        return 0U;
    }

    if (!arm64_map_pci_config_space(root)) {
        return 0U;
    }

    arm64_mpa_set_root(root);
    return root;
}

mem_protect_ops_t arm64_mem_protect_ops = {
    .supported_caps = MPA_CAP_VIRT | MPA_CAP_ASID | MPA_CAP_GLOBAL | MPA_CAP_HUGEPAGE | MPA_CAP_EXEC_PERM | MPA_CAP_WRITE | MPA_CAP_USER | MPA_CAP_DEVICE,
    .cpu_ops = {
        .make_table = arm64_mpa_make_table,
        .map_page = arm64_mpa_map_page,
        .unmap_page = arm64_mpa_unmap_page,
        .set_root = arm64_mpa_set_root,
        .flush_tlb_local = arm64_mpa_flush_tlb_local,
        .get_root = arm64_mpa_get_root,
    },
    .iommu_ops = {
        .probe = NULL, // Could be linked to SMMU probe later
    }
};

mem_protect_ops_t *active_mem_protect = &arm64_mem_protect_ops;
