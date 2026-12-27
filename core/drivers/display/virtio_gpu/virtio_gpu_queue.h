#ifndef BHARAT_VIRTIO_GPU_QUEUE_H
#define BHARAT_VIRTIO_GPU_QUEUE_H

#include <stdbool.h>
#include <stdint.h>

/* The first display of a virtio GPU, for a program that has its registers and its memory mapped.
 * The program draws in the picture, and bh_virtio_gpu_show() makes a part of it visible. There
 * is no interrupt and no 3D. */
#define BH_VIRTIO_GPU_QUEUE_BYTES 4096U /* at the start of the memory. The picture is behind it */
#define BH_VIRTIO_GPU_TIMEOUT_NS UINT64_C(2000000000)

typedef struct {
    void *registers;
    uint64_t registers_length;
    uint32_t common_offset;
    uint32_t notify_offset;
    uint32_t notify_multiplier;
    void *dma;
    uint64_t dma_address;
    uint32_t dma_length;
} bh_virtio_gpu_place_t;

typedef struct {
    uint32_t *pixels; /* XRGB8888, one row directly behind the other */
    uint32_t width, height;
    bool broken; /* the device answered nonsense or not at all, and is not used any more */
    /* The rest belongs to the driver */
    void *queue;
    uint64_t queue_address;
    volatile uint16_t *notify;
    uint64_t (*now)(void);
    uint64_t asked_ns;
    uint32_t waiting_for; /* commands that the device has not answered */
    uint16_t answered;    /* the position in the ring up to which the answers are read */
} bh_virtio_gpu_t;

/* Turns the display on, in the size that it asks for if the memory holds that. now: the time in
 * nanoseconds, for the longest wait for the device. */
bool bh_virtio_gpu_open(bh_virtio_gpu_t *gpu, const bh_virtio_gpu_place_t *place, uint64_t (*now)(void));

/* False while the device still works on the last part, and when it is broken. Never waits. */
bool bh_virtio_gpu_is_ready(bh_virtio_gpu_t *gpu);

/* Only when it is ready. The part must be inside of the picture. */
void bh_virtio_gpu_show(bh_virtio_gpu_t *gpu, uint32_t x, uint32_t y, uint32_t width, uint32_t height);

#endif
