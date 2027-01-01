#include "boot/boot_info.h"

// Basic memcmp/memcpy for freestanding env if needed
static size_t my_strlen(const char *str) {
    size_t len = 0;
    while (str && str[len] != '\0') {
        len++;
    }
    return len;
}

static int fdt_str_eq_local(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b && *a == *b) { a++; b++; }
    return (*a == *b);
}

void boot_info_init(boot_info_t *bi) {
    if (!bi) return;

    // Zero out the struct
    char *p = (char *)bi;
    for (size_t i = 0; i < sizeof(boot_info_t); i++) {
        p[i] = 0;
    }

    bi->magic = BHARAT_BOOT_INFO_MAGIC;
    bi->version = 1;

    bi->source = BOOT_SOURCE_UNKNOWN;
    bi->arch = BOOT_ARCH_UNKNOWN;

    bi->selected_mode = BOOT_MODE_NORMAL;
    bi->security_state = BOOT_SECURITY_UNKNOWN;

    bi->is_degraded = false;
    bi->degraded_reasons_mask = 0;

    bi->is_validated = false;
}

int boot_info_add_mem_region(boot_info_t *bi, uint64_t phys_start, uint64_t size, boot_mem_type_t type) {
    if (!bi || bi->magic != BHARAT_BOOT_INFO_MAGIC) {
        return -1; // BOOT_ERR_BAD_MAGIC
    }

    if (size == 0) {
        return -2; // BOOT_ERR_INVALID_MEM_RANGE
    }

    if (bi->mem_region_count >= BHARAT_BOOT_MAX_MEM_REGIONS) {
        return -3; // BOOT_ERR_TOO_MANY_MEM_REGIONS
    }

    bi->mem_regions[bi->mem_region_count].phys_start = phys_start;
    bi->mem_regions[bi->mem_region_count].size = size;
    bi->mem_regions[bi->mem_region_count].type = type;

    bi->mem_region_count++;

    return 0; // BOOT_OK
}

int boot_info_add_module(boot_info_t *bi, uint64_t phys_start, uint64_t size, const char *name) {
    if (!bi || bi->magic != BHARAT_BOOT_INFO_MAGIC) {
        return -1;
    }

    if (size == 0) {
        return -2;
    }

    if (bi->module_count >= BHARAT_BOOT_MAX_MODULES) {
        return -4; // BOOT_ERR_TOO_MANY_MODULES
    }

    bi->modules[bi->module_count].phys_start = phys_start;
    bi->modules[bi->module_count].size = size;
    bi->modules[bi->module_count].name = name;
    bi->modules[bi->module_count].flags = 0U;

    bi->module_count++;

    return 0;
}

int boot_info_set_cmdline(boot_info_t *bi, const char *cmdline, size_t len) {
    if (!bi || bi->magic != BHARAT_BOOT_INFO_MAGIC) {
        return -1;
    }

    if (!cmdline) return 0;

    size_t actual_len = len;
    if (actual_len == 0) {
        actual_len = my_strlen(cmdline);
    }

    if (actual_len >= BHARAT_BOOT_CMDLINE_MAX_LEN) {
        actual_len = BHARAT_BOOT_CMDLINE_MAX_LEN - 1;
    }

    for (size_t i = 0; i < actual_len; i++) {
        bi->cmdline[i] = cmdline[i];
    }
    bi->cmdline[actual_len] = '\0';

    return 0;
}

typedef struct {
    uint32_t magic;
    uint32_t abi_version;
    uint32_t header_size;
    uint32_t module_kind;
    uint32_t payload_offset;
    uint32_t payload_size;
    uint32_t target_arch;
    uint32_t elf_class;
    uint32_t flags;
    uint32_t name_length;
    uint32_t digest_algorithm;
    uint8_t payload_digest[32];
    char name[32];
    uint8_t padding[20];
} __attribute__((packed)) bh_boot_module_header_local_t;

_Static_assert(sizeof(bh_boot_module_header_local_t) == 128,
               "boot module header must match its versioned header_size");

int boot_info_finalize(boot_info_t *bi) {
    if (!bi || bi->magic != BHARAT_BOOT_INFO_MAGIC) {
        return -1;
    }

    // Set canonical pointer width
#if defined(__x86_64__) || defined(__aarch64__) || (defined(__riscv) && __riscv_xlen == 64)
    bi->pointer_width = 64;
#else
    bi->pointer_width = 32;
#endif

    // Resolve memory model defaults
#if defined(BHARAT_PROFILE_MPU_ONLY) || defined(BHARAT_ENABLE_MPU)
    bi->memory_model = BH_MEM_MODEL_MPU;
#elif defined(BHARAT_PROFILE_MMU_LITE)
    bi->memory_model = BH_MEM_MODEL_MMU_LITE;
#else
    bi->memory_model = BH_MEM_MODEL_MMU_FULL;
#endif

    // Set execution profile defaults
#if defined(BHARAT_KERNEL_PROFILE_RT)
    bi->execution_profile = 2; // RT
#elif defined(BHARAT_KERNEL_PROFILE_MIX)
    bi->execution_profile = 1; // MIX
#else
    bi->execution_profile = 0; // GP
#endif

    // Set device profile defaults
#if defined(BHARAT_PROFILE_DESKTOP)
    bi->device_profile = 1; // DESKTOP
#elif defined(BHARAT_PROFILE_RTOS)
    bi->device_profile = 2; // RTOS
#elif defined(BHARAT_PROFILE_EDGE)
    bi->device_profile = 3; // EDGE
#elif defined(BHARAT_PROFILE_CLOUD_VM_BASE) || defined(BHARAT_PROFILE_CLOUD_AWS_NITRO) || defined(BHARAT_PROFILE_CLOUD_AZURE_HYPERV) || defined(BHARAT_PROFILE_CLOUD_GCP_KVM)
    bi->device_profile = 4; // CLOUD_VM
#else
    bi->device_profile = 0;
#endif

    // Default CPU count
    bi->cpu_count = 1;

    // Process and interpret registered boot modules (including initrd/unwrapped)
    for (uint32_t i = 0; i < bi->module_count; i++) {
        uint64_t phys = bi->modules[i].phys_start;
        uint64_t size = bi->modules[i].size;

        if (size < 128) continue;

        // Obtain virtual pointer safely
        void *virt_ptr = NULL;
#ifdef BHARAT_HOST_TEST
        virt_ptr = (void *)(uintptr_t)phys;
#else
        extern void *physmap_phys_to_virt(uint64_t phys) __attribute__((weak));
        if (physmap_phys_to_virt) {
            virt_ptr = physmap_phys_to_virt(phys);
        }
        if (!virt_ptr) {
            virt_ptr = (void *)(uintptr_t)phys;
        }
#endif

        if (!virt_ptr) continue;

        // Check if the module starts with the Bharat boot-module container magic (0xB4A2D1A5)
        const bh_boot_module_header_local_t *hdr = (const bh_boot_module_header_local_t *)virt_ptr;
        extern void hal_serial_write(const char *s);
        hal_serial_write("[BOOT_INFO] Module magic=");
        for (int k = 7; k >= 0; k--) {
            uint32_t nib = (hdr->magic >> (k * 4)) & 0xF;
            char c = (nib < 10) ? ('0' + nib) : ('A' + nib - 10);
            char buf[2] = {c, '\0'};
            hal_serial_write(buf);
        }
        hal_serial_write("\n");

        if (hdr->magic == 0xB4A2D1A5) {
            // Found a valid container! Parse and normalize it.
            if (hdr->abi_version != 0x100 || hdr->header_size != 128 || hdr->payload_offset != 128 ||
                hdr->payload_size == 0 || hdr->payload_size > size - 128 ||
                hdr->module_kind < 1 || hdr->module_kind > 3 ||
                hdr->name_length == 0 || hdr->name_length >= sizeof(hdr->name) ||
                hdr->name[hdr->name_length] != 0 || phys > UINT64_MAX - size) {
                bi->is_degraded = true;
                bi->degraded_reasons_mask |= 0x1000;
                return -1;
            }

            /* A bundle concatenates the existing versioned containers. Expand
             * descriptors while preserving payload bounds and the root kind.
             * Each appended descriptor is validated by this same loop. */
            uint64_t consumed = 128ULL + hdr->payload_size;
            if (consumed < size) {
                if (size - consumed < 128 || bi->module_count >= BHARAT_BOOT_MAX_MODULES) {
                    bi->is_degraded = true;
                    bi->degraded_reasons_mask |= 0x1000;
                    return -1;
                }
                const bh_boot_module_header_local_t *suffix =
                    (const void *)((const uint8_t *)virt_ptr + consumed);
                if (suffix->magic != 0xB4A2D1A5 || suffix->module_kind != 3) {
                    bi->is_degraded = true;
                    bi->degraded_reasons_mask |= 0x1000;
                    return -1;
                }
                boot_module_t *next = &bi->modules[bi->module_count++];
                next->phys_start = phys + consumed;
                next->size = size - consumed;
                next->name = NULL;
            }

            // Assign name from stable name field inside the header
            bi->modules[i].name = hdr->name;

            // Strip the 128-byte header so it points directly to the ELF payload!
            bi->modules[i].phys_start = phys + 128;
            bi->modules[i].size = hdr->payload_size;

            /* The versioned container identifies the authoritative root. */
            if (hdr->module_kind == 1 || hdr->module_kind == 2) {
                bi->init_payload_phys = bi->modules[i].phys_start;
                bi->init_payload_size = bi->modules[i].size;
                bi->init_payload_kind = BH_BOOT_HANDOFF_USER_ELF;
            }
        } else {
            // Backwards-compatible raw module handling
            if (fdt_str_eq_local(bi->modules[i].name, "services/init") || fdt_str_eq_local(bi->modules[i].name, "initrd")) {
                bi->init_payload_phys = phys;
                bi->init_payload_size = size;
                bi->init_payload_kind = BH_BOOT_HANDOFF_USER_ELF;
                // Normalize its name to canonical "services/init"
                bi->modules[i].name = "services/init";
            }
        }
    }

    return 0;
}

int boot_info_discover_flash_xip(boot_info_t *bi, uint64_t flash_base, uint64_t flash_size) {
    if (!bi || bi->magic != BHARAT_BOOT_INFO_MAGIC) {
        return -1;
    }
    if (flash_base == 0ULL || flash_size < 4096ULL || (flash_base & 4095ULL) != 0ULL) {
        return -2;
    }
    if (flash_base > UINT64_MAX - flash_size) {
        return -2;
    }

    int discovered = 0;
    uint64_t offset = 4096ULL;
    while (offset < flash_size && bi->module_count < BHARAT_BOOT_MAX_MODULES) {
        uint64_t hdr_phys = flash_base + offset - 128ULL;
        const void *hdr_virt = NULL;
#ifdef BHARAT_HOST_TEST
        hdr_virt = (const void *)(uintptr_t)hdr_phys;
#else
        extern void *physmap_phys_to_virt(uint64_t phys) __attribute__((weak));
        if (physmap_phys_to_virt) {
            hdr_virt = physmap_phys_to_virt(hdr_phys);
        }
        if (!hdr_virt) {
            hdr_virt = (const void *)(uintptr_t)hdr_phys;
        }
#endif
        if (!hdr_virt) {
            break;
        }

        const bh_boot_module_header_local_t *hdr = (const bh_boot_module_header_local_t *)hdr_virt;
        if (hdr->magic != 0xB4A2D1A5U) {
            break;
        }
        if (hdr->abi_version != 0x0100U ||
            hdr->header_size != 128U ||
            hdr->payload_offset != 128U ||
            (hdr->flags & BH_BOOT_MOD_FLAG_FLASH_XIP) == 0U ||
            hdr->payload_size == 0U ||
            hdr->payload_size > (flash_size - offset) ||
            hdr->name_length == 0U ||
            hdr->name_length >= 32U ||
            hdr->name[hdr->name_length] != '\0') {
            break;
        }

        uint32_t idx = bi->module_count++;
        bi->modules[idx].phys_start = flash_base + offset;
        bi->modules[idx].size = hdr->payload_size;
        bi->modules[idx].name = hdr->name;
        bi->modules[idx].flags = BH_BOOT_MOD_FLAG_FLASH_XIP;
        discovered++;

        uint64_t next_off = offset + hdr->payload_size;
        if (next_off > UINT64_MAX - 4095ULL) {
            break;
        }
        offset = (next_off + 4095ULL) & ~4095ULL;
    }

    return discovered;
}

