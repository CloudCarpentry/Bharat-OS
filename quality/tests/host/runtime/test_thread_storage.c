#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include <thread_storage.h>

/* Where the linker expects a variable that is `offset` bytes into the program's thread-local
 * segment, as a distance from the pointer. From the ABI of each processor. */
static intptr_t distance(bh_thread_block_kind_t kind, const bh_thread_image_t *image) {
    const intptr_t words = 2 * (intptr_t)sizeof(uintptr_t);
    const intptr_t low = (intptr_t)image->alignment - 1;
    const intptr_t start = (intptr_t)image->start;
    const intptr_t size = (intptr_t)image->size;
    switch (kind) {
    case BH_THREAD_BLOCK_BELOW: return -size - ((-start - size) & low);
    case BH_THREAD_BLOCK_AFTER_WORDS: return words + ((start - words) & low);
    default: return 0;
    }
}

static _Thread_local uint32_t g_first = 0x12345678U;
static _Thread_local _Alignas(128) uint8_t g_second[200];

int main(void) {
    static const uintptr_t starts[] = {0x40001000U, 0x40001004U, 0x40001010U, 0x40001ff8U};
    static const size_t sizes[] = {1U, 4U, 8U, 60U, 64U, 4097U};
    uint32_t checked = 0U;
    for (uint32_t kind = 0U; kind < 3U; ++kind)
        for (size_t alignment = 1U; alignment <= 4096U; alignment *= 2U)
            for (uint32_t s = 0U; s < 4U; ++s)
                for (uint32_t n = 0U; n < 6U; ++n)
                    for (uintptr_t end = 0x7000000U; end < 0x7000000U + 64U; end += 3U) {
                        const bh_thread_image_t image = {.start = starts[s], .file_size = 0U,
                            .size = sizes[n], .alignment = alignment};
                        const bh_thread_place_t place =
                            bh_thread_storage_place((bh_thread_block_kind_t)kind, &image, end);
                        assert((intptr_t)(place.block - place.pointer) ==
                               distance((bh_thread_block_kind_t)kind, &image));
                        assert((place.block - image.start) % alignment == 0U);
                        assert(place.bottom <= place.block && place.bottom % sizeof(void *) == 0U);
                        assert(place.block + image.size <= end);
                        if (kind == BH_THREAD_BLOCK_AT) {
                            assert(place.bottom <= place.pointer);
                        } else {
                            /* The pointer's own words are part of what is taken */
                            assert(place.pointer % alignment == 0U && place.bottom <= place.pointer);
                            assert(place.pointer % sizeof(void *) == 0U);
                            assert(place.pointer + sizeof(uintptr_t) <= end);
                        }
                        assert(end - place.bottom <= bh_thread_storage_room(&image));
                        ++checked;
                    }

    /* This test is a program too, so its own file can be read in the same way */
    const bh_thread_image_t image = bh_thread_image();
    assert(image.size >= sizeof(g_first) + sizeof(g_second) && image.alignment >= 128U);
    static uint8_t memory[8192];
    assert(bh_thread_storage_room(&image) <= sizeof(memory));
    const bh_thread_place_t place =
        bh_thread_storage_fill(&image, (uintptr_t)memory + sizeof(memory));
#if defined(__x86_64__)
    uintptr_t mine;
    __asm__ volatile("movq %%fs:0, %0" : "=r"(mine));
    g_first = 1U;
    assert(*(uint32_t *)(place.pointer + ((uintptr_t)&g_first - mine)) == 0x12345678U);
    const uint8_t *second = (const uint8_t *)(place.pointer + ((uintptr_t)g_second - mine));
    assert((uintptr_t)second % 128U == 0U);
    for (uint32_t i = 0U; i < sizeof(g_second); ++i) assert(second[i] == 0U);
    assert(*(uintptr_t *)place.pointer == place.pointer);
#endif
    printf("thread storage: %u places, OK\n", checked);
    return 0;
}
