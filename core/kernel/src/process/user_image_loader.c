#include "process/user_image_loader.h"
#include "bharat/elf/elf_parser.h"
#include "bharat/elf/elf_load_plan.h"
#include "arch/arch_elf.h"
#include "mm.h"

#include "mm/physmap.h"
#include "mm/vm_mapping.h"
#include "mm/mem_account.h"
#include "mm/mpu_user_window.h"
#include "mm/demand_region.h"
#include "sched/sched.h"
#include "lib/base/string.h"
#include "console/console_core.h"
#include "boot/boot_session.h"
#include "hal/hal.h"
#include "hal/hal_boot.h"
#include "capability.h"
#include "ipc_endpoint.h"
#include "bharat_config.h"
#include "bharat/xip_layout.h"

// Temporarily undefine __KERNEL__ so we can include the UAPI header
// The build system adds both __KERNEL__ and __USER__ when compiling this object for some reason (or just __KERNEL__)
#ifdef __KERNEL__
#define __KERNEL_WAS_DEFINED__
#undef __KERNEL__
#endif

#ifdef __USER__
#define __USER_WAS_DEFINED__
#undef __USER__
#endif

#include <bharat/uapi/init/bootstrap.h>
#include <bharat/uapi/bootstrap/root_launch.h>

#ifdef __KERNEL_WAS_DEFINED__
#define __KERNEL__ 1
#endif

#if defined(BHARAT_CONFIG_NATIVE_USER_STACK_SIZE)
#define BH_USER_STACK_DEFAULT_SIZE BHARAT_CONFIG_NATIVE_USER_STACK_SIZE
#else
#define BH_USER_STACK_DEFAULT_SIZE (64U * 1024U)
#endif

_Static_assert(BH_USER_STACK_DEFAULT_SIZE >= 8192U &&
               BH_USER_STACK_DEFAULT_SIZE <= (64U * 1024U),
               "Native initial user stack size must be in [8 KiB, 64 KiB]");
_Static_assert((BH_USER_STACK_DEFAULT_SIZE & (PAGE_SIZE - 1U)) == 0U,
               "Native initial user stack size must be page-aligned");
#if defined(BHARAT_PROFILE_MPU_ONLY)
_Static_assert((BH_USER_STACK_DEFAULT_SIZE & (BH_USER_STACK_DEFAULT_SIZE - 1U)) == 0U,
               "MPU initial user stack size must be a power of two for single-region protection");
#endif

/* What programs of another personality may count on. Beyond the default size a page takes
 * memory when the program first uses it. */
#if defined(BHARAT_ENABLE_DEMAND_PAGING)
#define BH_USER_STACK_LARGE_SIZE (8U * 1024U * 1024U)
#else
#define BH_USER_STACK_LARGE_SIZE BH_USER_STACK_DEFAULT_SIZE
#endif
#define ELF_TYPE_OFFSET 16U /* e_type, little-endian */
#define ELF_TYPE_POSITION_INDEPENDENT 3U
#define BH_LOADER_MAX_PAGES ((16U * 1024U * 1024U) / PAGE_SIZE)

/* What a load has done so far, so that it can be undone */
typedef struct {
    uintptr_t start;
    size_t backed; /* bytes from start that have memory */
} loader_region_t;

typedef struct {
    address_space_t *aspace;
    loader_region_t regions[19];
    uint32_t region_count;
    uint32_t page_count;
} loader_txn_t;

#ifndef BH_MPU_MAX_REGIONS
#define BH_MPU_MAX_REGIONS 8U
#endif

/* What the file puts into a range. The rest of the range is zero. */
typedef struct {
    uint64_t start;
    const uint8_t *bytes;
    size_t size;
    bool executable;
    bool is_xip_flash;
} loader_content_t;

static kstatus_t elf_plan_prot_to_vm(uint32_t plan_prot, uint32_t *out_vm_prot) {
    const uint32_t known = BH_ELF_PROT_READ | BH_ELF_PROT_WRITE | BH_ELF_PROT_EXEC | BH_ELF_PROT_USER;
    if (!out_vm_prot || (plan_prot & ~known) != 0U || (plan_prot & BH_ELF_PROT_USER) == 0U) {
        return K_ERR_INVALID_ARG;
    }
    if ((plan_prot & BH_ELF_PROT_WRITE) != 0U && (plan_prot & BH_ELF_PROT_EXEC) != 0U) {
        return K_ERR_DENIED;
    }
    uint32_t vm = 0;
    if ((plan_prot & BH_ELF_PROT_READ) != 0U) vm |= VM_PROT_READ;
    if ((plan_prot & BH_ELF_PROT_WRITE) != 0U) vm |= VM_PROT_WRITE;
    if ((plan_prot & BH_ELF_PROT_EXEC) != 0U) vm |= VM_PROT_EXEC;
    if ((plan_prot & BH_ELF_PROT_USER) != 0U) vm |= VM_PROT_USER;
    *out_vm_prot = vm;
    return K_OK;
}

static bh_elf_machine_t loader_expected_machine(bool *supported) {
    return arch_elf_get_expected_machine(supported);
}



/* Writes every byte of the piece of the program's memory at va, which the kernel sees at view */
static void loader_fill(uint8_t *view, uint64_t va, size_t size, const loader_content_t *content) {
    size_t before = size; /* zeros in front of the file's bytes */
    size_t copied = 0U;
    if (content && content->size != 0U && content->start < va + size &&
        content->start + content->size > va) {
        before = content->start > va ? (size_t)(content->start - va) : 0U;
        const size_t skipped = content->start < va ? (size_t)(va - content->start) : 0U;
        copied = content->size - skipped;
        if (copied > size - before) copied = size - before;
        memcpy(view + before, content->bytes + skipped, copied);
    }
    memset(view, 0, before);
    memset(view + before + copied, 0, size - before - copied);
    if (content && content->executable) hal_cpu_write_back_code(view, size);
}

#if defined(BHARAT_PROFILE_MPU_ONLY)
/* Region protection does not translate, so the program runs wherever its block is and
 * has to be position-independent. The block stays with the address space until that is
 * destroyed, also when the load fails. */
static kstatus_t loader_place_image(address_space_t *aspace, bh_user_image_plan_v1_t *plan) {
    if (!plan->position_independent) return K_ERR_UNSUPPORTED;
    uint64_t image_end = 0;
    for (uint32_t i = 0; i < plan->segment_count; ++i) {
        uint64_t end = plan->segments[i].virtual_address + plan->segments[i].memory_size;
        if (end > image_end) image_end = end;
    }
    image_end = (image_end + PAGE_SIZE - 1ULL) & ~(PAGE_SIZE - 1ULL);
    /* Above the image: a guard page, the startup page, a guard page, the stack */
    kstatus_t status = mpu_user_window_claim(
        aspace, (size_t)image_end + 3U * PAGE_SIZE + BH_USER_STACK_DEFAULT_SIZE);
    if (status != K_OK) return status;
    for (uint32_t i = 0; i < plan->segment_count; ++i) {
        plan->segments[i].virtual_address += aspace->user_base;
    }
    plan->entry_point += aspace->user_base;
    return K_OK;
}

/* The size of the piece at start that gets its own region */
static size_t loader_piece(uintptr_t start, size_t size) {
    if (!prot_domain_needs_powers_of_two()) return size;
    size_t piece = start & (~start + 1U); /* alignment of start */
    if (piece == 0U) piece = (size_t)1 << (sizeof(size_t) * 8U - 1U);
    while (piece > size) piece /= 2U;
    return piece;
}

static kstatus_t loader_validate_xip_backing(const bh_user_image_t *image) {
    if ((image->flags & BH_USER_IMAGE_XIP_TRUSTED) == 0ULL) return K_ERR_DENIED;
    if (!image->bytes || image->size == 0U || image->flash_base == 0U || image->flash_size == 0U) {
        return K_ERR_INVALID_ARG;
    }
    uintptr_t bytes_addr = (uintptr_t)image->bytes;
    if (bytes_addr < image->flash_base || image->size > image->flash_size ||
        (bytes_addr - image->flash_base) > (image->flash_size - image->size)) {
        return K_ERR_INVALID_ARG;
    }
    return K_OK;
}

static uint32_t loader_count_pieces(uintptr_t start, size_t size) {
    uint32_t count = 0U;
    size_t done = 0U;
    while (done < size) {
        size_t p = loader_piece(start + done, size - done);
        if (p == 0U) break;
        done += p;
        count++;
    }
    return count;
}

static kstatus_t loader_place_xip_image(address_space_t *aspace, const bh_user_image_t *image,
                                        bh_user_image_plan_v1_t *plan, size_t *out_sram_charged) {
    *out_sram_charged = 0U;
    if (plan->position_independent) return K_ERR_UNSUPPORTED;
    if (plan->segment_count == 0U) return K_ERR_INVALID_ARG;

    const uintptr_t flash_start = image->flash_base;
    const size_t flash_len = image->flash_size;
    if (plan->entry_point < flash_start ||
        (plan->entry_point - flash_start) >= flash_len) {
        return K_ERR_INVALID_ARG;
    }

    bool entry_exec_flash = false;
    bool has_sram = false;
    uint64_t sram_min = UINT64_MAX;
    uint64_t sram_max = 0ULL;

    for (uint32_t i = 0U; i < plan->segment_count; ++i) {
        const bh_elf_load_segment_v1_t *seg = &plan->segments[i];
        const bool is_write = (seg->prot & BH_ELF_PROT_WRITE) != 0U;
        const bool is_exec = (seg->prot & BH_ELF_PROT_EXEC) != 0U;
        if (is_write && is_exec) return K_ERR_DENIED;

        if (!is_write) {
            if (seg->memory_size == 0U || seg->file_size != seg->memory_size) return K_ERR_INVALID_ARG;
            if (seg->virtual_address < flash_start || seg->memory_size > flash_len ||
                (seg->virtual_address - flash_start) > (flash_len - seg->memory_size)) {
                return K_ERR_INVALID_ARG;
            }
            if (is_exec && plan->entry_point >= seg->virtual_address &&
                plan->entry_point < seg->virtual_address + seg->memory_size) {
                entry_exec_flash = true;
            }
        } else {
            has_sram = true;
            if (seg->virtual_address < sram_min) sram_min = seg->virtual_address;
            uint64_t end = seg->virtual_address + seg->memory_size;
            if (end > sram_max) sram_max = end;
        }
    }

    if (!entry_exec_flash) return K_ERR_INVALID_ARG;

    uint64_t sram_aligned_min = has_sram ? (sram_min & ~(PAGE_SIZE - 1ULL)) : 0ULL;
    uint64_t sram_span = has_sram ? ((sram_max - sram_aligned_min + PAGE_SIZE - 1ULL) & ~(PAGE_SIZE - 1ULL)) : 0ULL;
    /* Rebased static ET_EXEC XIP images use gp-relative addressing over a single 4 KiB SRAM window. */
    if (has_sram && sram_aligned_min == 0ULL && sram_span > 4096ULL) return K_ERR_UNSUPPORTED;
    size_t sram_claim = BH_XIP_SRAM_CLAIM_BYTES(sram_span, BH_USER_STACK_DEFAULT_SIZE);

    if (aspace->account) {
        kstatus_t acc = mem_account_charge(aspace->account, sram_claim);
        if (acc != K_OK) return acc;
    }

    kstatus_t status = mpu_user_window_claim(aspace, sram_claim);
    if (status != K_OK) {
        if (aspace->account) mem_account_uncharge(aspace->account, sram_claim);
        return status;
    }
    *out_sram_charged = sram_claim;

    uint32_t regions_needed = 2U; /* stack (1+) + startup (1) */
    for (uint32_t i = 0U; i < plan->segment_count; ++i) {
        bh_elf_load_segment_v1_t *seg = &plan->segments[i];
        if ((seg->prot & BH_ELF_PROT_WRITE) != 0U) {
            seg->virtual_address = aspace->user_base + (seg->virtual_address - sram_aligned_min);
        }
        uint64_t aligned_start = seg->virtual_address & ~(PAGE_SIZE - 1ULL);
        uint64_t aligned_end = (seg->virtual_address + seg->memory_size + PAGE_SIZE - 1ULL) & ~(PAGE_SIZE - 1ULL);
        regions_needed += loader_count_pieces((uintptr_t)aligned_start, (size_t)(aligned_end - aligned_start));
    }

    if (regions_needed > BH_MPU_MAX_REGIONS) {
        if (aspace->account) mem_account_uncharge(aspace->account, sram_claim);
        *out_sram_charged = 0U;
        return K_ERR_NO_RESOURCES;
    }
    return K_OK;
}

/* Backs a page range with the RAM of the same address (or maps Flash directly for XIP),
 * in as few regions as the hardware allows. */
static kstatus_t loader_back_piece(loader_txn_t *txn, uintptr_t start, size_t size, uint32_t prot,
                                   const loader_content_t *content) {
    if (content && content->is_xip_flash) {
        if ((prot & VM_PROT_WRITE) != 0U) return K_ERR_DENIED;
        return prot_domain_map_region(txn->aspace->prot_domain, start, start, size, prot);
    }
    if (start < txn->aspace->user_base || size - 1U > txn->aspace->user_limit - start)
        return K_ERR_INVALID_ARG;
    loader_fill((uint8_t *)start, start, size, content);
    return prot_domain_map_region(txn->aspace->prot_domain, start, start, size, prot);
}

static kstatus_t loader_free_piece(loader_txn_t *txn, uintptr_t start, size_t size) {
    return prot_domain_unmap_region(txn->aspace->prot_domain, start, size);
}
#else
static size_t loader_piece(uintptr_t start, size_t size) {
    (void)start; (void)size;
    return PAGE_SIZE;
}

static kstatus_t loader_back_piece(loader_txn_t *txn, uintptr_t start, size_t size, uint32_t prot,
                                   const loader_content_t *content) {
    kstatus_t status = mem_account_charge(txn->aspace->account, size);
    if (status != K_OK) return status;
    /* loader_fill() writes all of it before the program can see it */
    void *page = pmm_alloc_page_ex(MEM_NORMAL, PMM_ALLOC_NONE);
    void *view = page ? physmap_phys_to_virt((phys_addr_t)(uintptr_t)page) : NULL;
    if (view) {
        loader_fill(view, start, size, content);
        status = prot_domain_map_region(txn->aspace->prot_domain, start,
                                        (phys_addr_t)(uintptr_t)page, size, prot);
    } else {
        status = K_ERR_NO_MEMORY;
    }
    if (status != K_OK) {
        if (page) pmm_free_page(page);
        mem_account_uncharge(txn->aspace->account, size);
    }
    return status;
}

static kstatus_t loader_free_piece(loader_txn_t *txn, uintptr_t start, size_t size) {
    uintptr_t page = 0;
    uint32_t prot = 0;
    kstatus_t status = prot_domain_query_region(txn->aspace->prot_domain, start, &page, &prot);
    if (status != K_OK) return status;
    status = prot_domain_unmap_region(txn->aspace->prot_domain, start, size);
    if (status != K_OK) return status; /* still mapped, so it must not be used again */
    pmm_free_page((void *)page);
    mem_account_uncharge(txn->aspace->account, size);
    return K_OK;
}
#endif

/* Gives memory to the region that was reserved last. content is NULL for zeros. */
static kstatus_t loader_back_region(loader_txn_t *txn, size_t size, uint32_t prot,
                                    const loader_content_t *content) {
    loader_region_t *region = &txn->regions[txn->region_count - 1U];
    while (region->backed < size) {
        if (txn->page_count >= BH_LOADER_MAX_PAGES) return K_ERR_NO_RESOURCES;
        const uintptr_t start = region->start + region->backed;
        const size_t piece = loader_piece(start, size - region->backed);
        kstatus_t status = loader_back_piece(txn, start, piece, prot, content);
        if (status != K_OK) return status;
        region->backed += piece;
        txn->page_count++;
        sched_pause_long_work();
    }
    return K_OK;
}

#if !defined(BHARAT_PROFILE_MPU_ONLY)
/* From now on the pages are freed when the address space is destroyed. An MPU build frees the
 * program's whole block then. */
static void loader_keep_pages(const loader_txn_t *txn) {
    for (uint32_t i = 0; i < txn->region_count; ++i) {
        vm_region_t *region = aspace_lookup_region(txn->aspace, txn->regions[i].start);
        if (region && txn->regions[i].backed != 0U)
            region->region_flags |= VM_REGION_FLAG_OWNS_PAGES;
    }
}

/* The kernel's view of a page that this load mapped */
static void *loader_page_view(const address_space_t *aspace, uintptr_t va) {
    uintptr_t physical = 0;
    uint32_t prot = 0;
    if (prot_domain_query_region(aspace->prot_domain, va, &physical, &prot) != K_OK) return NULL;
    return physmap_phys_to_virt((phys_addr_t)physical);
}

/* Gives a program of another personality the start that it expects. */
static kstatus_t loader_prepare_start(const bh_process_t *process, const address_space_t *aspace,
                                      const bh_user_image_t *image,
                                      const bh_user_image_plan_v1_t *plan, uint64_t load_offset,
                                      uintptr_t stack_top, bh_user_image_result_t *out) {
    const personality_ops_t *ops = process->personality_ops;
    if (!ops || !ops->prepare_start) return K_ERR_UNSUPPORTED;
    uint64_t image_end = 0;
    for (uint32_t i = 0; i < plan->segment_count; ++i) {
        const uint64_t end = plan->segments[i].virtual_address + plan->segments[i].memory_size;
        if (end > image_end) image_end = end;
    }
    out->brk_start = (uintptr_t)((image_end + PAGE_SIZE - 1ULL) & ~(PAGE_SIZE - 1ULL));

    uint8_t *pages[BH_USER_STACK_DEFAULT_SIZE / PAGE_SIZE];
    const size_t count = image->arguments ? sizeof(pages) / sizeof(pages[0]) : 1U;
    for (size_t i = 0; i < count; ++i) {
        pages[i] = loader_page_view(aspace, stack_top - (i + 1U) * PAGE_SIZE);
        if (!pages[i]) return K_ERR_VM_UNMAPPED;
    }

    const personality_start_t start = {
        .image = image->bytes, .image_size = image->size, .load_offset = load_offset,
        .entry_point = plan->entry_point, .name = image->name,
        .stack_page = pages[0], .stack_page_va = stack_top - PAGE_SIZE,
        .stack_page_size = PAGE_SIZE, .stack_pages = pages, .stack_page_count = count,
        .arguments = image->arguments};
    return ops->prepare_start(&start, &out->user_stack_top);
}
#endif

static void loader_txn_rollback(loader_txn_t *txn) {
    bool cleanup_failed = false;
    for (uint32_t i = txn->region_count; i > 0U; --i) {
        const loader_region_t *region = &txn->regions[i - 1U];
        for (size_t done = 0U; done < region->backed;) {
            const uintptr_t start = region->start + done;
            const size_t piece = loader_piece(start, region->backed - done);
            if (loader_free_piece(txn, start, piece) != K_OK) cleanup_failed = true;
            done += piece;
        }
        if (aspace_region_detach(txn->aspace, region->start) != K_OK) cleanup_failed = true;
    }
    if (cleanup_failed) {
        console_write_raw("[LOADER] rollback incomplete; poisoning address space\n", 52);
        aspace_mark_poisoned(txn->aspace);
    }
}

static void loader_write(const char *s) {
    console_write_raw(s, string_length(s));
}

static void loader_print_hex64(uint64_t value) {
    char buf[18];
    static const char hex[] = "0123456789ABCDEF";
    buf[0] = '0';
    buf[1] = 'x';
    for (uint32_t i = 0; i < 16U; ++i) {
        uint32_t shift = (15U - i) * 4U;
        buf[2U + i] = hex[(value >> shift) & 0xFU];
    }
    console_write_raw(buf, sizeof(buf));
}

static void loader_print_u32_dec(uint32_t value) {
    char buf[10];
    uint32_t pos = sizeof(buf);
    do {
        buf[--pos] = (char)('0' + (value % 10U));
        value /= 10U;
    } while (value != 0U && pos > 0U);
    console_write_raw(&buf[pos], sizeof(buf) - pos);
}

static void loader_print_kstatus(kstatus_t status) {
    if (status == K_OK) {
        loader_write("K_OK");
    } else if (status == K_ERR_INVALID_ARG) {
        loader_write("K_ERR_INVALID_ARG");
    } else if (status == K_ERR_UNSUPPORTED) {
        loader_write("K_ERR_UNSUPPORTED");
    } else if (status == K_ERR_DENIED) {
        loader_write("K_ERR_DENIED");
    } else if (status == K_ERR_NO_RESOURCES) {
        loader_write("K_ERR_NO_RESOURCES");
    } else if (status == K_ERR_NO_MEMORY) {
        loader_write("K_ERR_NO_MEMORY");
    } else if (status == K_ERR_VM_UNMAPPED) {
        loader_write("K_ERR_VM_UNMAPPED");
    } else {
        loader_write("K_ERR_OTHER");
    }
}

static const char *loader_machine_name(bh_elf_machine_t machine) {
    switch (machine) {
    case BH_ELF_MACHINE_X86_64:
        return "X86_64";
    case BH_ELF_MACHINE_AARCH64:
        return "AARCH64";
    case BH_ELF_MACHINE_RISCV64:
        return "RISCV64";
    case BH_ELF_MACHINE_ARM32:
        return "ARM32";
    case BH_ELF_MACHINE_RISCV32:
        return "RISCV32";
    default:
        return "UNKNOWN";
    }
}


static const char *loader_plan_status_name(int plan_res) {
    switch (plan_res) {
    case BH_ELF_PLAN_SUCCESS:
        return "BH_ELF_PLAN_SUCCESS";
    case BH_ELF_PLAN_ERR_MALFORMED:
        return "BH_ELF_PLAN_ERR_MALFORMED";
    case BH_ELF_PLAN_ERR_BOUNDS:
        return "BH_ELF_PLAN_ERR_BOUNDS";
    case BH_ELF_PLAN_ERR_OVERLAP:
        return "BH_ELF_PLAN_ERR_OVERLAP";
    case BH_ELF_PLAN_ERR_WX:
        return "BH_ELF_PLAN_ERR_WX";
    case BH_ELF_PLAN_ERR_ENTRY:
        return "BH_ELF_PLAN_ERR_ENTRY";
    case BH_ELF_PLAN_ERR_UNSUPPORTED:
        return "BH_ELF_PLAN_ERR_UNSUPPORTED";
    case BH_ELF_PLAN_ERR_LIMIT:
        return "BH_ELF_PLAN_ERR_LIMIT";
    case BH_ELF_PLAN_ERR_HEADER_SIZE:
        return "BH_ELF_PLAN_ERR_HEADER_SIZE";
    case BH_ELF_PLAN_ERR_MAGIC:
        return "BH_ELF_PLAN_ERR_MAGIC";
    case BH_ELF_PLAN_ERR_CLASS:
        return "BH_ELF_PLAN_ERR_CLASS";
    case BH_ELF_PLAN_ERR_TYPE:
        return "BH_ELF_PLAN_ERR_TYPE";
    case BH_ELF_PLAN_ERR_PARSE_SUMMARY:
        return "BH_ELF_PLAN_ERR_PARSE_SUMMARY";
    case BH_ELF_PLAN_ERR_SEGMENT_COUNT:
        return "BH_ELF_PLAN_ERR_SEGMENT_COUNT";
    case BH_ELF_PLAN_ERR_EXTRACT_SEGMENTS:
        return "BH_ELF_PLAN_ERR_EXTRACT_SEGMENTS";
    case BH_ELF_PLAN_ERR_FILE_MEM_SIZE:
        return "BH_ELF_PLAN_ERR_FILE_MEM_SIZE";
    case BH_ELF_PLAN_ERR_ALIGNMENT:
        return "BH_ELF_PLAN_ERR_ALIGNMENT";
    default:
        return "BH_ELF_PLAN_ERR_UNKNOWN";
    }
}

static void loader_print_fail(const bh_user_image_t *image, const char *stage, kstatus_t status) {
    if ((image->flags & BH_USER_IMAGE_REPLACES) != 0U) return;
    loader_write("INIT_LOAD_FAIL: stage=");
    console_write_raw(stage, string_length(stage));
    loader_write(" status=");
    loader_print_kstatus(status);
    loader_write("\nBOOT_FAIL: component=INIT stage=");
    console_write_raw(stage, string_length(stage));
    loader_write(" status=");
    loader_print_kstatus(status);
    loader_write("\n");
}

static void loader_stage(const bh_user_image_t *image, const char *line) {
    if ((image->flags & BH_USER_IMAGE_REPORT_STAGES) != 0U) loader_write(line);
}

static void loader_report_begin(const bh_user_image_t *image, bh_elf_machine_t expected_machine) {
    const uint8_t *b = (const uint8_t *)image->bytes;
    loader_write("INIT_LOAD_BEGIN: source=BOOT_MODULE phys_start=");
    loader_print_hex64((uint64_t)(uintptr_t)image->bytes);
    loader_write(" size=");
    loader_print_hex64((uint64_t)image->size);
    loader_write(" magic=");
    uint32_t magic = 0U;
    if (image->size >= 4U && b) {
        magic = ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) |
                ((uint32_t)b[2] << 8) | (uint32_t)b[3];
    }
    loader_print_hex64(magic);
    loader_write(" elf_class=");
    loader_print_u32_dec((image->size > 4U && b) ? b[4] : 0U);
    loader_write(" expected_machine=");
    const char *machine_name = loader_machine_name(expected_machine);
    console_write_raw(machine_name, string_length(machine_name));
    loader_write("\n");
}

/* Native programs are linked for the user range. A position-independent program of another
 * personality is linked at 0 and moved there by load_offset. */
static int loader_plan(bh_personality_kind_t personality, const address_space_t *aspace,
                       const void *bytes, size_t size, bh_elf_machine_t machine,
                       bh_user_image_plan_v1_t *plan, uint64_t *load_offset) {
#if defined(BHARAT_PROFILE_MPU_ONLY)
    /* Offsets in the program's block, which gets its address later */
    (void)personality; (void)aspace;
    *load_offset = 0U;
    const uint64_t base = 0U;
    const uint64_t limit = BHARAT_MPU_USER_SIZE;
#else
    const uint8_t *b = (const uint8_t *)bytes;
    const bool move = personality != BH_PERSONALITY_NATIVE && b && size > ELF_TYPE_OFFSET &&
                      b[ELF_TYPE_OFFSET] == ELF_TYPE_POSITION_INDEPENDENT;
    *load_offset = move ? aspace->user_base : 0U;
    const uint64_t base = aspace->user_base - *load_offset;
    const uint64_t limit = aspace->user_limit - *load_offset;
#endif
    return bh_elf_generate_load_plan_for_machine((const uint8_t *)bytes, size, base, limit, machine,
                                                 plan);
}

static kstatus_t loader_plan_status(int plan_res) {
    if (plan_res == BH_ELF_PLAN_SUCCESS) return K_OK;
    return plan_res == BH_ELF_PLAN_ERR_UNSUPPORTED ? K_ERR_UNSUPPORTED : K_ERR_INVALID_ARG;
}

kstatus_t bh_user_image_check(bh_personality_kind_t personality, const address_space_t *aspace,
                              const void *bytes, size_t size) {
    if (!aspace || !bytes) return K_ERR_INVALID_ARG;
    bool supported = false;
    const bh_elf_machine_t machine = loader_expected_machine(&supported);
    if (!supported) return K_ERR_UNSUPPORTED;
    bh_user_image_plan_v1_t plan;
    uint64_t load_offset;
    kstatus_t status = loader_plan_status(
        loader_plan(personality, aspace, bytes, size, machine, &plan, &load_offset));
#if defined(BHARAT_PROFILE_MPU_ONLY)
    if (status == K_OK && !plan.position_independent) status = K_ERR_UNSUPPORTED;
#endif
    return status;
}

#if defined(BHARAT_ENABLE_STACK_WATERMARK) && defined(BHARAT_PROFILE_MPU_ONLY)
#define BH_DIAG_WATERMARK_MAGIC 0x5A5A5A5AU
#define BH_DIAG_WATERMARK_SLOTS 16U
typedef struct {
    uint64_t pid;
    uintptr_t stack_base;
    uintptr_t stack_top;
    bool active;
} bh_diag_wm_slot_t;
static bh_diag_wm_slot_t g_diag_wm[BH_DIAG_WATERMARK_SLOTS];

static void bh_diag_wm_dec(size_t val) {
    char buf[24];
    size_t n = 0U;
    if (val == 0U) {
        loader_write("0");
        return;
    }
    while (val > 0U && n < sizeof(buf)) {
        buf[n++] = (char)('0' + (val % 10U));
        val /= 10U;
    }
    char out[24];
    for (size_t i = 0U; i < n; ++i) out[i] = buf[n - 1U - i];
    out[n] = '\0';
    loader_write(out);
}

static void bh_diag_stack_watermark_arm(uint64_t pid, uintptr_t s_base, uintptr_t s_top, uintptr_t u_sp) {
    if (s_base >= u_sp || (u_sp - s_base) <= 128U) return;
    uintptr_t fill_end = (u_sp - 64U) & ~(uintptr_t)3U;
    for (volatile uint32_t *p = (volatile uint32_t *)s_base; (uintptr_t)p < fill_end; ++p) {
        *p = BH_DIAG_WATERMARK_MAGIC;
    }
    for (uint32_t i = 0U; i < BH_DIAG_WATERMARK_SLOTS; ++i) {
        if (!g_diag_wm[i].active) {
            g_diag_wm[i] = (bh_diag_wm_slot_t){.pid = pid, .stack_base = s_base, .stack_top = s_top, .active = true};
            break;
        }
    }
}

void bh_diag_stack_watermark_report(uint64_t pid) {
    for (uint32_t i = 0U; i < BH_DIAG_WATERMARK_SLOTS; ++i) {
        if (!g_diag_wm[i].active || g_diag_wm[i].pid != pid) continue;
        uintptr_t s_base = g_diag_wm[i].stack_base;
        uintptr_t s_top = g_diag_wm[i].stack_top;
        g_diag_wm[i].active = false;
        uintptr_t first_dirty = s_top;
        for (const volatile uint32_t *p = (const volatile uint32_t *)s_base; (uintptr_t)p < s_top; ++p) {
            if (*p != BH_DIAG_WATERMARK_MAGIC) {
                first_dirty = (uintptr_t)p;
                break;
            }
        }
        size_t reserved = s_top - s_base;
        size_t used = s_top - first_dirty;
        loader_write("STACK_WATERMARK: pid=");
        bh_diag_wm_dec((size_t)pid);
        loader_write(" reserved=");
        bh_diag_wm_dec(reserved);
        loader_write(" used=");
        bh_diag_wm_dec(used);
        loader_write(" headroom=");
        bh_diag_wm_dec(reserved - used);
        loader_write("\n");
        break;
    }
}
#endif

kstatus_t bh_user_image_load(
    bh_process_t *process,
    address_space_t *aspace,
    const bh_user_image_t *image,
    bh_user_image_result_t *out)
{
    if (!process || !aspace || !image || !out) {
        return K_ERR_INVALID_ARG;
    }

    *out = (bh_user_image_result_t){0};

    bool machine_supported = false;
    bh_elf_machine_t expected_machine = loader_expected_machine(&machine_supported);
    if (!machine_supported) {
        loader_print_fail(image, "ELF_HEADER", K_ERR_UNSUPPORTED);
        return K_ERR_UNSUPPORTED;
    }

    if ((image->flags & BH_USER_IMAGE_REPORT_STAGES) != 0U) loader_report_begin(image, expected_machine);

    const bool is_xip = (image->backing == BH_IMAGE_BACKING_FLASH_XIP);
    if (image->backing != BH_IMAGE_BACKING_RAM_COPIED && !is_xip) {
        loader_print_fail(image, "BACKING", K_ERR_UNSUPPORTED);
        return K_ERR_UNSUPPORTED;
    }

    size_t xip_sram_charged = 0U;
    bh_user_image_plan_v1_t plan;
    uint64_t load_offset = 0U;
    int plan_res = 0;

    if (is_xip) {
#if !defined(BHARAT_PROFILE_MPU_ONLY)
        loader_print_fail(image, "XIP_PROFILE", K_ERR_UNSUPPORTED);
        return K_ERR_UNSUPPORTED;
#else
        kstatus_t bstat = loader_validate_xip_backing(image);
        if (bstat != K_OK) {
            loader_print_fail(image, "XIP_BACKING", bstat);
            return bstat;
        }
        plan_res = bh_elf_generate_load_plan_for_machine(
            (const uint8_t *)image->bytes, image->size, 0ULL, UINT64_MAX, expected_machine, &plan);
#endif
    } else {
        plan_res = loader_plan(process->personality.kind, aspace, image->bytes, image->size,
                               expected_machine, &plan, &load_offset);
    }

    if (plan_res != BH_ELF_PLAN_SUCCESS) {
        kstatus_t mapped = loader_plan_status(plan_res);
        if ((image->flags & BH_USER_IMAGE_REPLACES) != 0U) return mapped;
        loader_write("INIT_LOAD_FAIL: stage=ELF_PLAN status=");
        const char *plan_status = loader_plan_status_name(plan_res);
        console_write_raw(plan_status, string_length(plan_status));
        loader_write("\nBOOT_FAIL: component=INIT stage=ELF_PLAN status=");
        console_write_raw(plan_status, string_length(plan_status));
        loader_write("\n");
        return mapped;
    }
    loader_stage(image, "INIT_STAGE: ELF_HEADER_VALID\n");
    loader_stage(image, "INIT_STAGE: ELF_PLAN_VALID\n");

    kstatus_t status = K_OK;
#if defined(BHARAT_PROFILE_MPU_ONLY)
    if (is_xip) {
        status = loader_place_xip_image(aspace, image, &plan, &xip_sram_charged);
    } else {
        status = loader_place_image(aspace, &plan);
    }
    if (status != K_OK) {
        loader_print_fail(image, "USER_MEMORY", status);
        return status;
    }
#else
    for (uint32_t i = 0; i < plan.segment_count; ++i)
        plan.segments[i].virtual_address += load_offset;
    plan.entry_point += load_offset;
#endif

    loader_txn_t txn = {.aspace = aspace};
    bool has_code = false;

    for (uint32_t i = 0; i < plan.segment_count; ++i) {
        bh_elf_load_segment_v1_t *seg = &plan.segments[i];
        uint32_t prot = 0;
        status = elf_plan_prot_to_vm(seg->prot, &prot);
        if (status != K_OK) { loader_print_fail(image, "ELF_PROTECTION", status); goto fail; }

        uint64_t start_addr = seg->virtual_address;
        uint64_t aligned_start = start_addr & ~(PAGE_SIZE - 1ULL);
        uint64_t end_addr = start_addr + seg->memory_size;
        uint64_t aligned_end = (end_addr + PAGE_SIZE - 1ULL) & ~(PAGE_SIZE - 1ULL);
        uint64_t map_size = aligned_end - aligned_start;

        uint32_t map_flags = VM_MAP_FIXED;
        if ((prot & VM_PROT_EXEC) != 0U) map_flags |= VM_MAP_EXEC_OK;

        vm_region_t *region;
        status = aspace_region_reserve(aspace, aligned_start, map_size, prot, map_flags, VM_INHERIT_NONE, &region);
        if (status != K_OK) { loader_print_fail(image, "REGION_RESERVE", status); goto fail; }
        txn.regions[txn.region_count++].start = (uintptr_t)aligned_start;

        const bool seg_xip_flash = is_xip && ((prot & VM_PROT_WRITE) == 0U);
        const loader_content_t content = {
            .start = start_addr, .bytes = (const uint8_t *)image->bytes + seg->file_offset,
            .size = (size_t)seg->file_size, .executable = (prot & VM_PROT_EXEC) != 0U,
            .is_xip_flash = seg_xip_flash};
        has_code = has_code || (!seg_xip_flash && content.executable);
        status = loader_back_region(&txn, (size_t)map_size, prot, &content);
        if (status != K_OK) { loader_print_fail(image, "PAGE_MAP", status); goto fail; }
    }
    if (has_code) hal_cpu_publish_code(false);
    loader_stage(image, "INIT_STAGE: SEGMENTS_MAPPED\n");

#if defined(BHARAT_PROFILE_MPU_ONLY)
    uintptr_t stack_top = (uintptr_t)(aspace->user_limit + 1ULL); /* aligned: one region */
#else
    uintptr_t stack_top = (aspace->user_limit & ~(PAGE_SIZE - 1ULL));
#endif
    uintptr_t stack_base = stack_top - BH_USER_STACK_DEFAULT_SIZE;
    uintptr_t guard_base = stack_base - PAGE_SIZE;
    out->user_stack_top = stack_top;
    vm_region_t *stack_region;
    status = aspace_region_reserve(aspace, stack_base, BH_USER_STACK_DEFAULT_SIZE, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_USER, VM_MAP_FIXED, VM_INHERIT_NONE, &stack_region);
    if (status != K_OK) { loader_print_fail(image, "STACK_READY", status); goto fail; }
    txn.regions[txn.region_count++].start = stack_base;
    status = loader_back_region(&txn, BH_USER_STACK_DEFAULT_SIZE, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_USER, NULL);
    if (status != K_OK) { loader_print_fail(image, "STACK_READY", status); goto fail; }
#if !defined(BHARAT_PROFILE_MPU_ONLY)
    if (process->personality.kind != BH_PERSONALITY_NATIVE) {
        const size_t more = BH_USER_STACK_LARGE_SIZE - BH_USER_STACK_DEFAULT_SIZE;
        if (more != 0U) {
            status = demand_region_reserve(aspace, stack_base - more, more,
                                           VM_PROT_READ | VM_PROT_WRITE | VM_PROT_USER,
                                           VM_MAP_FIXED, VM_INHERIT_NONE, &stack_region);
            if (status != K_OK) { loader_print_fail(image, "STACK_READY", status); goto fail; }
            txn.regions[txn.region_count++].start = stack_base - more;
            guard_base -= more;
        }
        status = loader_prepare_start(process, aspace, image, &plan, load_offset, stack_top, out);
        if (status != K_OK) { loader_print_fail(image, "PERSONALITY_START", status); goto fail; }
    }
    out->entry_point = plan.entry_point;
    out->aspace = aspace;
    if ((image->flags & BH_USER_IMAGE_REPLACES) != 0U) {
        loader_keep_pages(&txn);
        return K_OK;
    }
#endif
    loader_stage(image, "INIT_STAGE: STACK_READY\n");

    uintptr_t startup_va = guard_base - PAGE_SIZE;
    vm_region_t *startup_region;
    status = aspace_region_reserve(aspace, startup_va, PAGE_SIZE, VM_PROT_READ | VM_PROT_USER, VM_MAP_FIXED, VM_INHERIT_NONE, &startup_region);
    if (status != K_OK) { loader_print_fail(image, "STARTUP_READY", status); goto fail; }
    txn.regions[txn.region_count++].start = startup_va;
    status = loader_back_region(&txn, PAGE_SIZE, VM_PROT_READ | VM_PROT_USER, NULL);
    if (status != K_OK) { loader_print_fail(image, "STARTUP_READY", status); goto fail; }
    uintptr_t startup_phys = 0;
    uint32_t startup_prot = 0;
    status = prot_domain_query_region(aspace->prot_domain, startup_va, &startup_phys, &startup_prot);
    if (status != K_OK) { loader_print_fail(image, "STARTUP_READY", status); goto fail; }
    void *startup_kvirt = physmap_phys_to_virt((phys_addr_t)startup_phys);
    if (!startup_kvirt) { status = K_ERR_VM_UNMAPPED; loader_print_fail(image, "STARTUP_READY", status); goto fail; }
    bharat_user_startup_t *startup = (bharat_user_startup_t *)startup_kvirt;
    startup->abi_version = 1;
    startup->struct_size = sizeof(bharat_user_startup_t);
    startup->argc = 0;
    startup->flags = BH_USER_STARTUP_FLAG_ROOT_LAUNCH_EXTENSION;
    startup->argv = 0;
    startup->envp = 0;
    startup->bootstrap.abi_version = 1;
    startup->bootstrap.struct_size = sizeof(bharat_bootstrap_info_t);
    startup->bootstrap.boot_session_id = bh_boot_session_id();
    startup->bootstrap.kernel_instance_id = 0;
    startup->bootstrap.home_core_id = hal_cpu_get_id();
    startup->bootstrap.available_kernel_mask = (1ULL << 0);
    startup->bootstrap.online_core_mask = (1ULL << bh_smp_get_online_core_count()) - 1U;
    uint32_t root_self_cap = 0;
    if (process->security_sandbox_ctx && cap_table_grant(process->security_sandbox_ctx, CAP_TYPE_PROCESS, (uint64_t)(uintptr_t)process, CAP_RIGHT_PROCESS_MANAGE | CAP_RIGHT_RESOURCE_ALLOC | CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_UNMAP | CAP_RIGHT_QUERY | CAP_RIGHT_DELEGATE, &root_self_cap) != 0) {
        status = K_ERR_NO_RESOURCES; loader_print_fail(image, "STARTUP_READY", status); goto fail;
    }
    startup->bootstrap.self_process_cap = root_self_cap;
    uint32_t root_bootstrap_cap = 0;
    const cap_rights_mask_t bootstrap_rights = CAP_RIGHT_BOOTSTRAP_LAUNCH | CAP_RIGHT_BOOTSTRAP_BIND | CAP_RIGHT_DELEGATE |
        ((image->flags & BH_USER_IMAGE_WATCHDOG_AUTHORITY) ? CAP_RIGHT_BOOTSTRAP_WATCHDOG : CAP_RIGHT_NONE);
    if ((image->flags & BH_USER_IMAGE_BOOTSTRAP_AUTHORITY) && process->security_sandbox_ctx && cap_table_grant(process->security_sandbox_ctx, CAP_TYPE_BOOTSTRAP, (uint64_t)(uintptr_t)process, bootstrap_rights, &root_bootstrap_cap) != 0) {
        if (root_self_cap) cap_table_revoke(process->security_sandbox_ctx, root_self_cap);
        status = K_ERR_NO_RESOURCES; loader_print_fail(image, "STARTUP_READY", status); goto fail;
    }
    startup->bootstrap.bootstrap_cap = root_bootstrap_cap;

    uint32_t namesvc_send_cap = 0;
    uint32_t namesvc_recv_cap = 0;
    if (process->security_sandbox_ctx && ipc_endpoint_create_bound(process->security_sandbox_ctx, &namesvc_send_cap, &namesvc_recv_cap) != 0) {
        if (root_bootstrap_cap) cap_table_revoke(process->security_sandbox_ctx, root_bootstrap_cap);
        if (root_self_cap) cap_table_revoke(process->security_sandbox_ctx, root_self_cap);
        status = K_ERR_NO_RESOURCES; loader_print_fail(image, "STARTUP_READY", status); goto fail;
    }
    startup->bootstrap.local_kernel_endpoint = 0;
    startup->bootstrap.system_control_endpoint = 0;
    startup->bootstrap.namesvc_endpoint = namesvc_send_cap;
    startup->bootstrap.service_receive_endpoint = namesvc_recv_cap;
    bh_root_launch_info_t *root_launch =
        (bh_root_launch_info_t *)((uint8_t *)startup + sizeof(*startup));
    root_launch->version = BH_ROOT_LAUNCH_ABI_VERSION;
    root_launch->size = sizeof(*root_launch);
    root_launch->runtime_model =
        (bh_userspace_runtime_model_t)BHARAT_USERSPACE_RUNTIME_MODEL;
    root_launch->flags = 0;
    root_launch->root_module_kind = 1;
    root_launch->root_module_id = 0;
    root_launch->boot_session_id = startup->bootstrap.boot_session_id;
    root_launch->bundle_manifest_id = 0;
    loader_stage(image, "INIT_STAGE: STARTUP_READY\n");

    out->entry_point = plan.entry_point;
    out->startup_va = startup_va;
    out->aspace = aspace;
    out->self_process_cap = root_self_cap;
#if !defined(BHARAT_PROFILE_MPU_ONLY)
    loader_keep_pages(&txn);
#endif
    process->brk_start = out->brk_start;
    process->brk_current = out->brk_start;
#if defined(BHARAT_ENABLE_STACK_WATERMARK) && defined(BHARAT_PROFILE_MPU_ONLY)
    bh_diag_stack_watermark_arm(process->process_id, stack_base, stack_top, out->user_stack_top);
#endif
    return K_OK;

fail:
    loader_txn_rollback(&txn);
    if (xip_sram_charged > 0U && aspace->account) {
        mem_account_uncharge(aspace->account, xip_sram_charged);
    }
    *out = (bh_user_image_result_t){0};
    return status;
}
