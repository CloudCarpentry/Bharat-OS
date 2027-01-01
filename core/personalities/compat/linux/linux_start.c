#include "linux_start.h"

#include <bharat/elf/elf_parser.h>
#include "lib/base/string.h"
#include "time/ktime.h"

#define PT_INTERP 3U
/* A program has the word size of the kernel. */
#define PHDR_SIZE (sizeof(uintptr_t) == 8U ? 56U : 32U)
#define MAX_LOAD_SEGMENTS 16U
#define STACK_ALIGNMENT 16U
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

/* The stack from its end downwards. Its pages are not next to each other in the kernel. */
typedef struct {
    const personality_start_t *start;
    size_t pages;
} stack_t;

static void stack_put(const stack_t *stack, uintptr_t va, const void *bytes, size_t size) {
    const size_t page_size = stack->start->stack_page_size;
    for (size_t done = 0U; done < size;) {
        const size_t offset = (va + done) % page_size;
        const size_t page = (stack->start->stack_page_va - (va + done - offset)) / page_size;
        const size_t part = size - done < page_size - offset ? size - done : page_size - offset;
        uint8_t *view = page == 0U ? stack->start->stack_page : stack->start->stack_pages[page];
        memcpy(view + offset, (const uint8_t *)bytes + done, part);
        done += part;
    }
}

static uintptr_t put_word(const stack_t *stack, uintptr_t va, uintptr_t word) {
    stack_put(stack, va, &word, sizeof(word));
    return va + sizeof(word);
}

/* The addresses of count strings that follow each other, and then 0 */
static uintptr_t put_list(const stack_t *stack, uintptr_t va, uint32_t count, const char **string,
                          uintptr_t *string_va) {
    for (uint32_t i = 0; i < count; ++i) {
        const size_t size = strlen(*string) + 1U;
        va = put_word(stack, va, *string_va);
        *string += size;
        *string_va += size;
    }
    return put_word(stack, va, 0U);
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

    const char *name = start->name ? start->name : "";
    const size_t name_size = strlen(name) + 1U;
    const personality_arguments_t only_name = {.strings = name, .size = name_size, .arguments = 1U};
    const personality_arguments_t *given = start->arguments ? start->arguments : &only_name;
    uint64_t random[2];
    fill_start_bytes(random);

    /* From the top: the name, the strings, the random bytes, then the vectors with argc lowest */
    const stack_t stack = {.start = start, .pages = start->stack_pages ? start->stack_page_count : 1U};
    const uintptr_t top = start->stack_page_va + start->stack_page_size;
    const size_t room = stack.pages * start->stack_page_size;
    const uintptr_t vector[] = {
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
    };
    enum { LAST_WORDS = 6 }; /* AT_RANDOM, AT_EXECFN and AT_NULL */
    /* argc, and the 0 at the end of both lists. A string has at least one byte, so this cannot
     * overflow. */
    const size_t words = 3U + (size_t)given->arguments + given->environment +
                         sizeof(vector) / sizeof(vector[0]) + LAST_WORDS;
    if (name_size > room || given->size > room || words > room / sizeof(uintptr_t) ||
        name_size + given->size + sizeof(random) + words * sizeof(uintptr_t) +
            2U * STACK_ALIGNMENT > room) return K_ERR_OVERFLOW;

    const uintptr_t aligned = ~(uintptr_t)(STACK_ALIGNMENT - 1U);
    const uintptr_t name_va = top - name_size;
    uintptr_t string_va = name_va - given->size;
    const uintptr_t random_va = (string_va - sizeof(random)) & aligned;
    const uintptr_t sp = (random_va - words * sizeof(uintptr_t)) & aligned;
    stack_put(&stack, name_va, name, name_size);
    stack_put(&stack, string_va, given->strings, given->size);
    stack_put(&stack, random_va, random, sizeof(random));

    const char *string = given->strings;
    uintptr_t at = put_word(&stack, sp, given->arguments);
    at = put_list(&stack, at, given->arguments, &string, &string_va);
    at = put_list(&stack, at, given->environment, &string, &string_va);
    stack_put(&stack, at, vector, sizeof(vector));
    const uintptr_t last[LAST_WORDS] = {AT_RANDOM, random_va, AT_EXECFN, name_va, AT_NULL, 0U};
    stack_put(&stack, at + sizeof(vector), last, sizeof(last));
    *out_sp = sp;
    return K_OK;
}
