#ifndef BHARAT_VIRTIO_INPUT_QUEUE_H
#define BHARAT_VIRTIO_INPUT_QUEUE_H

#include <stdbool.h>
#include <stdint.h>

/* A virtio input device for a program that has its registers and its queue memory mapped.
 * The device keeps up to BH_VIRTIO_INPUT_EVENTS until the program takes them. */
#define BH_VIRTIO_INPUT_EVENTS 64U
#define BH_VIRTIO_INPUT_DMA_BYTES 4096U
#define BH_VIRTIO_INPUT_RESET_NS UINT64_C(100000000)

typedef struct {
    void *registers;
    uint64_t registers_length;
    uint32_t common_offset;
    uint32_t notify_offset;
    uint32_t notify_multiplier;
    uint32_t config_offset;
    uint32_t status_offset; /* of the interrupt status, or 0: the device shall not interrupt */
    void *dma;
    uint64_t dma_address;
} bh_virtio_input_place_t;

typedef struct {
    uint16_t type; /* EV_* of Linux, as virtio defines it */
    uint16_t code;
    int32_t value;
} bh_virtio_input_event_t;

typedef struct {
    void *dma;
    volatile uint16_t *notify;
    volatile uint8_t *status; /* or NULL */
    uint16_t size;
    uint16_t seen;
    bool broken; /* the device answered nonsense, and is not used any more */
    bool has_keys;
    bool has_pointer;
    bool has_touch; /* several fingers, in protocol B of Linux */
    uint32_t axis_max[2]; /* of an absolute pointer or a touch screen, otherwise 0 */
} bh_virtio_input_t;

/* now: the time in nanoseconds, for the longest wait for the device */
bool bh_virtio_input_open(bh_virtio_input_t *input, const bh_virtio_input_place_t *place,
                          uint64_t (*now)(void));

/* Takes one event out of the queue. False if there is none. */
bool bh_virtio_input_next(bh_virtio_input_t *input, bh_virtio_input_event_t *out);

/* Tells the device about the room that bh_virtio_input_next() made */
void bh_virtio_input_done(bh_virtio_input_t *input);

/* To be called after an interrupt, and before taking the events: one that comes later
 * interrupts again */
void bh_virtio_input_acknowledge(bh_virtio_input_t *input);

#endif
