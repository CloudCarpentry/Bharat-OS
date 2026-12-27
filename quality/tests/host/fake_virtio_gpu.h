#ifndef BHARAT_TEST_FAKE_VIRTIO_GPU_H
#define BHARAT_TEST_FAKE_VIRTIO_GPU_H

/* A virtio GPU made of memory. It works whenever the driver looks at the clock, and checks
 * every command as the specification of virtio 1.2, section 5.7, describes it. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "virtio_gpu_queue.h"

#define GPU_COMMON 0x100U
#define GPU_NOTIFY 0x200U
#define GPU_NOTIFY_MULTIPLIER 4U
#define GPU_DMA_ADDRESS 0x123450000ULL
#define GPU_DMA_LENGTH (BH_VIRTIO_GPU_QUEUE_BYTES + 1024U * 768U * 4U)
#define GPU_LONGEST_COMMANDS 16U

static struct {
    uint32_t registers[1024];
    uint64_t dma[GPU_DMA_LENGTH / 8U];
    uint32_t screen[1024 * 768]; /* what a person would see */
    uint32_t host[1024 * 768];   /* the copy of the picture in the device */
    uint32_t width, height, enabled; /* what the monitor asks for */
    uint32_t created_width, created_height, commands[GPU_LONGEST_COMMANDS], command_count;
    uint64_t clock;
    uint16_t seen;
    bool backed, shown, stopped;
    uint32_t failing; /* the command that the device refuses */
    uint32_t extra_answers;
} g_gpu;

static uint8_t *gpu_memory(uint64_t address, uint32_t length) {
    assert(address >= GPU_DMA_ADDRESS && address - GPU_DMA_ADDRESS + length <= GPU_DMA_LENGTH);
    return (uint8_t *)g_gpu.dma + (address - GPU_DMA_ADDRESS);
}
static uint32_t word(const uint8_t *from, uint32_t at) {
    uint32_t value;
    memcpy(&value, from + at, sizeof(value));
    return value;
}
static uint16_t half(const uint8_t *from, uint32_t at) {
    uint16_t value;
    memcpy(&value, from + at, sizeof(value));
    return value;
}
static uint64_t gpu_register64(uint32_t at) {
    return word((uint8_t *)g_gpu.registers, GPU_COMMON + at) |
           (uint64_t)word((uint8_t *)g_gpu.registers, GPU_COMMON + at + 4U) << 32;
}

static void gpu_copy(const uint8_t *command, const uint32_t *from, uint32_t *to) {
    const uint32_t x = word(command, 24U), y = word(command, 28U);
    const uint32_t width = word(command, 32U), height = word(command, 36U);
    assert(width != 0U && height != 0U && x + width <= g_gpu.created_width &&
           y + height <= g_gpu.created_height);
    for (uint32_t row = y; row < y + height; ++row)
        memcpy(to + row * g_gpu.created_width + x, from + row * g_gpu.created_width + x, width * 4U);
}

static uint32_t gpu_do(const uint8_t *command, uint8_t *answer) {
    const uint32_t type = word(command, 0U);
    assert(word(command, 4U) == 0U); /* no fence */
    if (g_gpu.command_count < GPU_LONGEST_COMMANDS) g_gpu.commands[g_gpu.command_count] = type;
    ++g_gpu.command_count;
    if (type == g_gpu.failing) return 0x1200U;
    switch (type) {
    case 0x100U: { /* display info */
        const uint32_t info[] = {0U, 0U, g_gpu.width, g_gpu.height, g_gpu.enabled};
        memcpy(answer + 24, info, sizeof(info));
        return 0x1101U;
    }
    case 0x101U: /* create */
        assert(word(command, 24U) == 1U && word(command, 28U) == 2U && g_gpu.created_width == 0U);
        g_gpu.created_width = word(command, 32U);
        g_gpu.created_height = word(command, 36U);
        assert(g_gpu.created_width * g_gpu.created_height <= 1024U * 768U);
        break;
    case 0x106U: /* memory of the picture */
        assert(word(command, 24U) == 1U && word(command, 28U) == 1U);
        assert((word(command, 32U) | (uint64_t)word(command, 36U) << 32) ==
               GPU_DMA_ADDRESS + BH_VIRTIO_GPU_QUEUE_BYTES);
        assert(word(command, 40U) == g_gpu.created_width * g_gpu.created_height * 4U);
        g_gpu.backed = true;
        break;
    case 0x103U: /* scanout */
        assert(g_gpu.backed && word(command, 32U) == g_gpu.created_width &&
               word(command, 36U) == g_gpu.created_height && word(command, 40U) == 0U &&
               word(command, 44U) == 1U);
        g_gpu.shown = true;
        break;
    case 0x105U: /* copy from the memory */
        assert(g_gpu.shown && word(command, 48U) == 1U);
        assert((word(command, 40U) | (uint64_t)word(command, 44U) << 32) ==
               ((uint64_t)word(command, 28U) * g_gpu.created_width + word(command, 24U)) * 4U);
        gpu_copy(command, (uint32_t *)(void *)gpu_memory(GPU_DMA_ADDRESS + BH_VIRTIO_GPU_QUEUE_BYTES, 0U),
                 g_gpu.host);
        break;
    case 0x104U: /* flush */
        assert(g_gpu.shown && word(command, 40U) == 1U);
        gpu_copy(command, g_gpu.host, g_gpu.screen);
        break;
    default: assert(!"a command that the driver should not send");
    }
    return 0x1100U;
}

static void gpu_work(void) {
    const uint8_t *registers = (uint8_t *)g_gpu.registers;
    if (g_gpu.stopped || half(registers, GPU_COMMON + 28U) != 1U) return;
    const uint32_t size = half(registers, GPU_COMMON + 24U);
    const uint8_t *available = gpu_memory(gpu_register64(40U), 6U + 2U * size);
    uint8_t *used = gpu_memory(gpu_register64(48U), 6U + 8U * size);
    while (g_gpu.seen != half(available, 2U)) {
        const uint32_t head = half(available, 4U + 2U * (g_gpu.seen % size));
        const uint8_t *first = gpu_memory(gpu_register64(32U) + 16U * head, 16U);
        assert(half(first, 12U) == 1U); /* the device reads it, and another follows */
        const uint8_t *second = gpu_memory(gpu_register64(32U) + 16U * half(first, 14U), 16U);
        assert(half(second, 12U) == 2U && word(second, 8U) == 408U);
        uint8_t *answer = gpu_memory(word(second, 0U) | (uint64_t)word(second, 4U) << 32, 408U);
        const uint32_t type =
            gpu_do(gpu_memory(word(first, 0U) | (uint64_t)word(first, 4U) << 32, word(first, 8U)), answer);
        memcpy(answer, &type, sizeof(type));
        const uint32_t entry[2] = {head, 408U};
        memcpy(used + 4U + 8U * (g_gpu.seen % size), entry, sizeof(entry));
        ++g_gpu.seen;
        const uint16_t index = (uint16_t)(g_gpu.seen + g_gpu.extra_answers);
        memcpy(used + 2, &index, sizeof(index));
    }
}

static uint64_t gpu_now(void) {
    gpu_work();
    return g_gpu.clock += 1000000U;
}

static void gpu_reset(uint32_t width, uint32_t height) {
    memset(&g_gpu, 0, sizeof(g_gpu));
    memset(g_gpu.dma, 0xA5, BH_VIRTIO_GPU_QUEUE_BYTES);
    g_gpu.width = width;
    g_gpu.height = height;
    g_gpu.enabled = 1U;
    uint8_t *common = (uint8_t *)g_gpu.registers + GPU_COMMON;
    common[4] = 1U;   /* VERSION_1 */
    common[24] = 64U; /* size of the queue */
    common[30] = 3U;  /* queue_notify_off */
}

#endif
