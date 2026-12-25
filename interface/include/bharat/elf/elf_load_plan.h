#ifndef BHARAT_ELF_LOAD_PLAN_H
#define BHARAT_ELF_LOAD_PLAN_H

#include <stdint.h>
#include <stddef.h>

typedef enum {
    BH_ELF_PLAN_SUCCESS = 0,
    BH_ELF_PLAN_ERR_MALFORMED = -1,
    BH_ELF_PLAN_ERR_BOUNDS = -2,
    BH_ELF_PLAN_ERR_OVERLAP = -3,
    BH_ELF_PLAN_ERR_WX = -4,
    BH_ELF_PLAN_ERR_ENTRY = -5,
    BH_ELF_PLAN_ERR_UNSUPPORTED = -6,
    BH_ELF_PLAN_ERR_LIMIT = -7,

    /* Granular malformed sub-check error codes */
    BH_ELF_PLAN_ERR_HEADER_SIZE = -101,
    BH_ELF_PLAN_ERR_MAGIC = -102,
    BH_ELF_PLAN_ERR_CLASS = -103,
    BH_ELF_PLAN_ERR_TYPE = -104,
    BH_ELF_PLAN_ERR_PARSE_SUMMARY = -105,
    BH_ELF_PLAN_ERR_SEGMENT_COUNT = -106,
    BH_ELF_PLAN_ERR_EXTRACT_SEGMENTS = -107,
    BH_ELF_PLAN_ERR_FILE_MEM_SIZE = -108,
    BH_ELF_PLAN_ERR_ALIGNMENT = -109,
} bh_elf_plan_error_t;

#define BH_ELF_PROT_READ  (1U << 0)
#define BH_ELF_PROT_WRITE (1U << 1)
#define BH_ELF_PROT_EXEC  (1U << 2)
#define BH_ELF_PROT_USER  (1U << 3)

typedef enum {
    BH_ELF_MACHINE_X86_64 = 0,
    BH_ELF_MACHINE_AARCH64 = 1,
    BH_ELF_MACHINE_RISCV64 = 2,
    BH_ELF_MACHINE_ARM32 = 3,
    BH_ELF_MACHINE_RISCV32 = 4
} bh_elf_machine_t;


typedef struct {
    uint64_t virtual_address;
    uint64_t physical_address;
    uint64_t file_offset;
    uint64_t file_size;
    uint64_t memory_size;
    uint32_t flags;
    uint32_t alignment;
    uint32_t prot;
} bh_elf_load_segment_v1_t;

typedef struct {
    uint64_t entry_point;
    uint32_t segment_count;
    bh_elf_load_segment_v1_t segments[16];

    uint64_t stack_size;
    uint64_t guard_size;
    uint64_t startup_page_size;
    uint32_t position_independent; /* 1: may be loaded at any page-aligned offset */
} bh_user_image_plan_v1_t;

int bh_elf_generate_load_plan_for_machine(const uint8_t *bytes, size_t size, uint64_t user_base, uint64_t user_limit, bh_elf_machine_t expected_machine, bh_user_image_plan_v1_t *out_plan);
int bh_elf_generate_load_plan(const uint8_t *bytes, size_t size, uint64_t user_base, uint64_t user_limit, bh_user_image_plan_v1_t *out_plan);

#endif // BHARAT_ELF_LOAD_PLAN_H
