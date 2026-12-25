#include <stdint.h>

#include <bharat/uapi/init/bootstrap.h>

/*
 * Entry point of a position-independent program. The kernel loads such a program at any
 * address and does not read its relocations, so the program applies them itself before
 * any other code runs. Until then nothing here may use a pointer from the image's data.
 */

#if __SIZEOF_POINTER__ == 8
typedef uint64_t image_word_t;
#define RELOC_TYPE(info) ((uint32_t)(info))
#else
typedef uint32_t image_word_t;
#define RELOC_TYPE(info) ((uint32_t)(info) & 0xFFU)
#endif

#if defined(__riscv)
#define RELOC_RELATIVE 3U
#elif defined(__aarch64__)
#define RELOC_RELATIVE 1027U
#elif defined(__arm__)
#define RELOC_RELATIVE 23U
#elif defined(__x86_64__)
#define RELOC_RELATIVE 8U
#else
#error "no relative relocation type for this architecture"
#endif

#define DYN_NULL 0U
#define DYN_RELA 7U
#define DYN_RELASZ 8U
#define DYN_REL 17U
#define DYN_RELSZ 18U

typedef struct {
    image_word_t tag;
    image_word_t value;
} image_dynamic_t;

typedef struct {
    image_word_t offset;
    image_word_t info;
} image_rel_t;

typedef struct {
    image_word_t offset;
    image_word_t info;
    image_word_t addend;
} image_rela_t;

/* Both come from the linker, which places the image at address 0. Hidden symbols are
 * reached relative to the program counter. */
extern const char __ehdr_start[] __attribute__((visibility("hidden")));
extern const image_dynamic_t _DYNAMIC[] __attribute__((visibility("hidden")));

void _start(const bharat_user_startup_t *startup) __attribute__((visibility("hidden")));
void bharat_pie_start(const bharat_user_startup_t *startup);

__attribute__((used)) void bharat_pie_start(const bharat_user_startup_t *startup) {
    const image_word_t base = (image_word_t)(uintptr_t)__ehdr_start;
    image_word_t rel = 0, rel_size = 0, rela = 0, rela_size = 0;

    for (const image_dynamic_t *entry = _DYNAMIC; entry->tag != DYN_NULL; ++entry) {
        if (entry->tag == DYN_REL) rel = entry->value;
        if (entry->tag == DYN_RELSZ) rel_size = entry->value;
        if (entry->tag == DYN_RELA) rela = entry->value;
        if (entry->tag == DYN_RELASZ) rela_size = entry->value;
    }

    const image_rel_t *rel_entry = (const image_rel_t *)(uintptr_t)(base + rel);
    for (image_word_t i = 0; i < rel_size / sizeof(*rel_entry); ++i) {
        if (RELOC_TYPE(rel_entry[i].info) != RELOC_RELATIVE) __builtin_trap();
        *(image_word_t *)(uintptr_t)(base + rel_entry[i].offset) += base;
    }

    const image_rela_t *rela_entry = (const image_rela_t *)(uintptr_t)(base + rela);
    for (image_word_t i = 0; i < rela_size / sizeof(*rela_entry); ++i) {
        if (RELOC_TYPE(rela_entry[i].info) != RELOC_RELATIVE) __builtin_trap();
        *(image_word_t *)(uintptr_t)(base + rela_entry[i].offset) = base + rela_entry[i].addend;
    }

    _start(startup);
}
