#include "linux_start.h"

#include <bharat/elf/elf_parser.h>
#include "lib/base/string.h"
#include "time/ktime.h"

#define PT_INTERP 3U
/* A program has the word size of the kernel. */
#define PHDR_SIZE (sizeof(uintptr_t) == 8U ? 56U : 32U)
#define MAX_LOAD_SEGMENTS 16U
#define STACK_ALIGNMENT 16U
#define NAME_MAX_BYTES 32U
#define CLOCK_TICKS_PER_SECOND 100U /* what Linux tells every program */

enum { /* the auxiliary vector, from <linux/auxvec.h> */
    AT_NULL = 0, AT_PHDR = 3, AT_PHENT = 4, AT_PHNUM = 5, AT_PAGESZ = 6, AT_BASE = 7,
    AT_FLAGS = 8, AT_ENTRY = 9, AT_UID = 11, AT_EUID = 12, AT_GID = 13, AT_EGID = 14,
    AT_CLKTCK = 17, AT_SECURE = 23, AT_RANDOM = 25, AT_EXECFN = 31,
};

__attribute__((weak)) bool arch_random_u64(uint64_t *out) {
    (void)out;
    return false;
}

/* The C library makes its stack guard from these bytes and cannot start without them. On
 * a CPU without random numbers they only differ from one start to the next. */
static void fill_start_bytes(uint64_t bytes[2]) {
    for (uint32_t i = 0; i < 2U; ++i) {
        if (!arch_random_u64(&bytes[i]))
            bytes[i] = (bh_ktime_now() + i) * UINT64_C(0x9E3779B97F4A7C15);
    }
}

/* Where the program finds its own program headers in memory. 0: nowhere */
static uint64_t headers_in_memory(const personality_start_t *start, const elf_summary_t *elf) {
    elf_segment_t segments[MAX_LOAD_SEGMENTS];
    size_t count = 0;
    const uint64_t size = (uint64_t)elf->program_header_count * PHDR_SIZE;
    if (elf_extract_load_segments(start->image, start->image_size, segments, MAX_LOAD_SEGMENTS,
                                  &count) != ELF_PARSE_OK) return 0U;
    for (size_t i = 0; i < count; ++i) {
        const elf_segment_t *segment = &segments[i];
        if (elf->program_header_offset < segment->file_offset) continue;
        const uint64_t offset = elf->program_header_offset - segment->file_offset;
        if (offset <= segment->file_size && size <= segment->file_size - offset)
            return segment->virtual_address + offset + start->load_offset;
    }
    return 0U;
}

/* A program that asks for a loader needs shared libraries, and there are no files yet. */
static bool needs_loader(const personality_start_t *start, const elf_summary_t *elf) {
    for (uint32_t i = 0; i < elf->program_header_count; ++i) {
        uint32_t type;
        memcpy(&type, start->image + elf->program_header_offset + i * PHDR_SIZE,
               sizeof(type));
        if (type == PT_INTERP) return true;
    }
    return false;
}

kstatus_t linux_prepare_start(const personality_start_t *start, uintptr_t *out_sp) {
    if (!start || !start->image || !start->stack_page || !out_sp) return K_ERR_INVALID_ARG;
    elf_summary_t elf;
    if (elf_parse_image(start->image, start->image_size, &elf) != ELF_PARSE_OK ||
        elf.program_header_entry_size != PHDR_SIZE ||
        elf.program_header_count == 0U ||
        elf.program_header_offset > start->image_size ||
        elf.program_header_count * PHDR_SIZE >
            start->image_size - elf.program_header_offset) return K_ERR_INVALID_ARG;
    if (needs_loader(start, &elf)) return K_ERR_UNSUPPORTED;
    const uint64_t headers = headers_in_memory(start, &elf);
    if (headers == 0U) return K_ERR_UNSUPPORTED;

    char name[NAME_MAX_BYTES] = {0};
    if (start->name) strncpy(name, start->name, sizeof(name) - 1U);
    uint64_t random[2];
    fill_start_bytes(random);

    /* From the top: the name, the random bytes, then the vectors with argc lowest */
    const size_t name_at = start->stack_page_size - sizeof(name);
    const size_t random_at = name_at - sizeof(random);
    const uintptr_t name_va = start->stack_page_va + name_at;
    const uintptr_t vectors[] = {
        1U, name_va, 0U, /* argc, argv */
        0U,              /* envp */
        AT_PHDR, (uintptr_t)headers,
        AT_PHENT, PHDR_SIZE,
        AT_PHNUM, elf.program_header_count,
        AT_PAGESZ, start->stack_page_size,
        AT_BASE, 0U,
        AT_FLAGS, 0U,
        AT_ENTRY, (uintptr_t)start->entry_point,
        AT_UID, 0U, AT_EUID, 0U, AT_GID, 0U, AT_EGID, 0U,
        AT_SECURE, 0U,
        AT_CLKTCK, CLOCK_TICKS_PER_SECOND,
        AT_RANDOM, start->stack_page_va + random_at,
        AT_EXECFN, name_va,
        AT_NULL, 0U,
    };
    if (start->stack_page_size < sizeof(vectors) + sizeof(random) + sizeof(name) + STACK_ALIGNMENT)
        return K_ERR_INVALID_ARG;
    const size_t vectors_at = (random_at - sizeof(vectors)) & ~(size_t)(STACK_ALIGNMENT - 1U);

    memcpy(start->stack_page + name_at, name, sizeof(name));
    memcpy(start->stack_page + random_at, random, sizeof(random));
    memcpy(start->stack_page + vectors_at, vectors, sizeof(vectors));
    *out_sp = start->stack_page_va + vectors_at;
    return K_OK;
}
