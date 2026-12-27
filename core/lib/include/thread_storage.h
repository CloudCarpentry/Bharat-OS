#ifndef BHARAT_THREAD_STORAGE_H
#define BHARAT_THREAD_STORAGE_H

#include <stddef.h>
#include <stdint.h>
#include <bharat/uapi/bootstrap/service_launch.h>
#include <bharat/vm/memory.h>

/*
 * The memory of variables marked _Thread_local. Each thread has a block with its own copy of
 * them, at the top of its stack. A register points to the block. The linker has fixed the
 * distance of every variable from that pointer, in the way of the processor's ABI.
 *
 * The first thread gets its block in _start(), and the others in bh_thread_run().
 */

/* What the file says about these variables. size is 0 if the program has none. */
typedef struct {
    uintptr_t start;     /* of the initial values, which nobody changes */
    size_t file_size;    /* the rest is zero */
    size_t size;
    size_t alignment;    /* a power of two */
} bh_thread_image_t;

typedef enum {
    BH_THREAD_BLOCK_BELOW,      /* x86_64: ends at the pointer, where the pointer itself is */
    BH_THREAD_BLOCK_AFTER_WORDS, /* ARM: starts two words after it */
    BH_THREAD_BLOCK_AT,         /* RISC-V: starts at it */
} bh_thread_block_kind_t;

#if defined(__x86_64__)
#define BH_THREAD_BLOCK BH_THREAD_BLOCK_BELOW
#elif defined(__riscv)
#define BH_THREAD_BLOCK BH_THREAD_BLOCK_AT
#else
#define BH_THREAD_BLOCK BH_THREAD_BLOCK_AFTER_WORDS
#endif

typedef struct {
    uintptr_t bottom;  /* everything from here to the given end is taken */
    uintptr_t block;   /* where the variables start */
    uintptr_t pointer; /* what the register holds */
} bh_thread_place_t;

/* Finds the place of a thread's variables below end. */
static inline bh_thread_place_t bh_thread_storage_place(bh_thread_block_kind_t kind,
                                                        const bh_thread_image_t *image,
                                                        uintptr_t end) {
    const uintptr_t word = sizeof(uintptr_t);
    const uintptr_t alignment = image->alignment < 2U * word ? 2U * word : image->alignment;
    const uintptr_t low = alignment - 1U;
    bh_thread_place_t place;
    if (kind == BH_THREAD_BLOCK_BELOW) {
        place.pointer = (end - word) & ~low;
        /* The block starts at an address that ends like the one in the file */
        place.block = place.pointer - image->size;
        place.block -= (place.block - image->start) & (image->alignment - 1U);
        place.bottom = place.block & ~low;
        return place;
    }
    const uintptr_t before = kind == BH_THREAD_BLOCK_AFTER_WORDS ? 2U * word : 0U;
    place.bottom = (end - image->size - before - alignment) & ~low;
    place.block = place.bottom + before;
    place.block += (image->start - place.block) & (image->alignment - 1U);
    place.pointer = before != 0U ? place.bottom : place.block;
    return place;
}

/* What bh_thread_storage_place() takes at most */
static inline size_t bh_thread_storage_room(const bh_thread_image_t *image) {
    return image->size + 3U * image->alignment + 6U * sizeof(uintptr_t);
}

/* ---- Of the program that this is part of ---- */

#if __SIZEOF_POINTER__ == 8
typedef struct {
    uint32_t type, flags;
    uint64_t offset, address, physical, file_size, size, alignment;
} bh_thread_segment_t;
#define BH_THREAD_SEGMENTS_AT 32U /* e_phoff */
#define BH_THREAD_SEGMENTS 56U    /* e_phnum */
#else
typedef struct {
    uint32_t type, offset, address, physical, file_size, size, flags, alignment;
} bh_thread_segment_t;
#define BH_THREAD_SEGMENTS_AT 28U
#define BH_THREAD_SEGMENTS 44U
#endif

/* The file header, which is in memory. From the linker. */
extern const char __ehdr_start[] __attribute__((visibility("hidden")));

static inline bh_thread_image_t bh_thread_image(void) {
    const unsigned char *file = (const unsigned char *)__ehdr_start;
    const bh_thread_segment_t *segments = (const bh_thread_segment_t *)(const void *)(
        file + *(const uintptr_t *)(const void *)(file + BH_THREAD_SEGMENTS_AT));
    const uint32_t count = *(const uint16_t *)(const void *)(file + BH_THREAD_SEGMENTS);
    const uint32_t is_loaded = 1U, is_thread_local = 7U;
    uintptr_t moved_by = 0U;
    bh_thread_image_t image = {0U, 0U, 0U, 1U};
    for (uint32_t i = 0U; i < count; ++i) {
        const bh_thread_segment_t *segment = &segments[i];
        if (segment->type == is_loaded && segment->offset == 0U)
            moved_by = (uintptr_t)file - (uintptr_t)segment->address;
        if (segment->type == is_thread_local) {
            image.start = (uintptr_t)segment->address;
            image.file_size = (size_t)segment->file_size;
            image.size = (size_t)segment->size;
            if (segment->alignment != 0U) image.alignment = (size_t)segment->alignment;
        }
    }
    image.start += moved_by;
    return image;
}

/* Gives a thread that does not run yet, or the caller, its variables with their initial
 * values. bh_thread_pointer_set() is still to be called, by that thread. */
static inline bh_thread_place_t bh_thread_storage_fill(const bh_thread_image_t *image,
                                                       uintptr_t end) {
    const bh_thread_place_t place = bh_thread_storage_place(BH_THREAD_BLOCK, image, end);
    unsigned char *to = (unsigned char *)place.block;
    const unsigned char *from = (const unsigned char *)image->start;
    for (size_t i = 0U; i < image->size; ++i) to[i] = i < image->file_size ? from[i] : 0U;
    if (BH_THREAD_BLOCK == BH_THREAD_BLOCK_BELOW)
        *(uintptr_t *)place.pointer = place.pointer; /* the ABI reads it from there */
    return place;
}

/* process_cap is the program's own capability. Returns 0 or the kernel's status. */
static inline long bh_thread_pointer_set(uint32_t process_cap, uintptr_t pointer) {
#if defined(__riscv)
    (void)process_cap;
    __asm__ volatile("mv tp, %0" : : "r"(pointer) : "memory");
    return 0;
#elif defined(__aarch64__)
    (void)process_cap;
    __asm__ volatile("msr tpidr_el0, %0" : : "r"(pointer) : "memory");
    return 0;
#else
    return bh_shared_invoke(process_cap, BH_PROCESS_OP_SET_THREAD_POINTER,
                            (const void *)pointer, 0);
#endif
}

/* Calls run(argument) in the first thread of a program, with its variables below on the stack.
 * Nothing before this may use such a variable. Returns what run() returned, or -1. */
static inline int bh_thread_storage_run(uint32_t process_cap, int (*run)(const void *),
                                        const void *argument) {
    const bh_thread_image_t image = bh_thread_image();
    if (image.size != 0U) {
        const size_t room = bh_thread_storage_room(&image);
        unsigned char *memory = __builtin_alloca(room);
        const bh_thread_place_t place = bh_thread_storage_fill(&image, (uintptr_t)memory + room);
        if (bh_thread_pointer_set(process_cap, place.pointer) != 0) return -1;
    }
    return run(argument);
}

#if defined(__arm__) && !defined(__aarch64__)
/* The compiler calls it to find the variables, and expects that it changes no register but r0 */
__attribute__((naked, used, weak)) void *__aeabi_read_tp(void) {
    __asm__ volatile("mrc p15, 0, r0, c13, c0, 3\n bx lr");
}
#endif

#endif
