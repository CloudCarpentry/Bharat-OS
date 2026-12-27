/* The driver of the virtio GPU against a device made of memory. */
#undef NDEBUG
#include "fake_virtio_gpu.h"

#include <stdio.h>

static bh_virtio_gpu_place_t place(void) {
    return (bh_virtio_gpu_place_t){.registers = g_gpu.registers,
        .registers_length = sizeof(g_gpu.registers), .common_offset = GPU_COMMON,
        .notify_offset = GPU_NOTIFY, .notify_multiplier = GPU_NOTIFY_MULTIPLIER, .dma = g_gpu.dma,
        .dma_address = GPU_DMA_ADDRESS, .dma_length = GPU_DMA_LENGTH};
}

static bool opens(uint32_t width, uint32_t height) {
    static bh_virtio_gpu_t gpu;
    gpu_reset(width, height);
    const bh_virtio_gpu_place_t where = place();
    assert(bh_virtio_gpu_open(&gpu, &where, gpu_now));
    assert(gpu.width == g_gpu.created_width && gpu.height == g_gpu.created_height && g_gpu.shown);
    return gpu.width == width && gpu.height == height;
}

static void check_sizes(void) {
    assert(opens(800U, 480U) && opens(1024U, 768U) && opens(240U, 240U));
    /* Larger than the memory, too large to multiply, or nonsense: the default size */
    assert(!opens(1920U, 1080U) && g_gpu.created_width == 1024U && g_gpu.created_height == 768U);
    assert(!opens(0x10000U, 0x10000U) && !opens(UINT32_MAX, 100U) && !opens(0U, 0U));
}

static void check_places_are_refused(void) {
    bh_virtio_gpu_t gpu;
#define REFUSED(change)                                                                     \
    do {                                                                                    \
        gpu_reset(800U, 480U);                                                              \
        bh_virtio_gpu_place_t where = place();                                              \
        change;                                                                             \
        assert(!bh_virtio_gpu_open(&gpu, &where, gpu_now) && !g_gpu.shown);                 \
    } while (0)
    REFUSED(where.common_offset = sizeof(g_gpu.registers) - 55U);
    REFUSED(where.common_offset = UINT32_MAX);
    REFUSED(where.common_offset += 2U);
    REFUSED(where.notify_offset = UINT32_MAX);
    REFUSED(where.notify_offset += 1U);
    REFUSED(where.notify_multiplier = UINT32_MAX);
    REFUSED(where.dma_length = BH_VIRTIO_GPU_QUEUE_BYTES - 1U);
    REFUSED(where.dma_length = GPU_DMA_LENGTH - 1U; g_gpu.enabled = 0U); /* no room at all */
    REFUSED(g_gpu.registers[(GPU_COMMON + 4U) / 4U] = 0U);  /* not virtio 1 */
    REFUSED(g_gpu.registers[(GPU_COMMON + 24U) / 4U] = 2U); /* a queue that is too short */
    REFUSED(g_gpu.stopped = true);
    REFUSED(g_gpu.failing = 0x100U);
    REFUSED(g_gpu.failing = 0x101U);
    REFUSED(g_gpu.failing = 0x106U);
    REFUSED(g_gpu.failing = 0x103U);
}

static void check_drawing(void) {
    bh_virtio_gpu_t gpu;
    gpu_reset(800U, 480U);
    const bh_virtio_gpu_place_t where = place();
    assert(bh_virtio_gpu_open(&gpu, &where, gpu_now) && bh_virtio_gpu_is_ready(&gpu));
    const uint16_t *notified =
        (uint16_t *)(void *)((uint8_t *)g_gpu.registers + GPU_NOTIFY + 3U * GPU_NOTIFY_MULTIPLIER);
    assert(*notified == 0U);

    for (uint32_t i = 0; i < 800U * 480U; ++i) gpu.pixels[i] = i;
    g_gpu.command_count = 0U;
    bh_virtio_gpu_show(&gpu, 10U, 20U, 30U, 40U);
    assert(!bh_virtio_gpu_is_ready(&gpu) && !gpu.broken); /* it does not wait */
    gpu_work();
    assert(bh_virtio_gpu_is_ready(&gpu) && g_gpu.command_count == 2U);
    assert(g_gpu.commands[0] == 0x105U && g_gpu.commands[1] == 0x104U);
    assert(g_gpu.screen[20U * 800U + 10U] == 20U * 800U + 10U &&
           g_gpu.screen[59U * 800U + 39U] == 59U * 800U + 39U);
    assert(g_gpu.screen[20U * 800U + 9U] == 0U && g_gpu.screen[60U * 800U + 10U] == 0U);

    for (uint32_t i = 0; i < 70000U; ++i) { /* the 16 bit positions start again */
        gpu.pixels[0] = i;
        bh_virtio_gpu_show(&gpu, 0U, 0U, 1U, 1U);
        gpu_work();
        assert(bh_virtio_gpu_is_ready(&gpu) && g_gpu.screen[0] == i);
    }

    /* A device that does not answer is given up after a while */
    g_gpu.stopped = true;
    bh_virtio_gpu_show(&gpu, 0U, 0U, 800U, 480U);
    assert(!bh_virtio_gpu_is_ready(&gpu) && !gpu.broken);
    g_gpu.clock += BH_VIRTIO_GPU_TIMEOUT_NS;
    assert(!bh_virtio_gpu_is_ready(&gpu) && gpu.broken);
    g_gpu.stopped = false;
    gpu_work();
    assert(!bh_virtio_gpu_is_ready(&gpu)); /* and is not used again */
}

static void check_wrong_answers(void) {
    bh_virtio_gpu_t gpu;
    const uint32_t refused[] = {0x105U, 0x104U, 0U};
    for (uint32_t i = 0; i < 3U; ++i) {
        gpu_reset(800U, 480U);
        const bh_virtio_gpu_place_t where = place();
        assert(bh_virtio_gpu_open(&gpu, &where, gpu_now));
        g_gpu.failing = refused[i];
        g_gpu.extra_answers = refused[i] == 0U ? 1U : 0U; /* more answers than commands */
        bh_virtio_gpu_show(&gpu, 0U, 0U, 1U, 1U);
        gpu_work();
        assert(!bh_virtio_gpu_is_ready(&gpu) && gpu.broken);
    }
}

int main(void) {
    check_sizes();
    check_places_are_refused();
    check_drawing();
    check_wrong_answers();
    puts("The virtio GPU shows what is drawn");
    return 0;
}
