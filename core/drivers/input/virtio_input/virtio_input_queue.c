#include "virtio_input_queue.h"

#include <device_order.h>
#include <stddef.h>

enum { STATUS_ACKNOWLEDGE = 1, STATUS_DRIVER = 2, STATUS_DRIVER_OK = 4, STATUS_FEATURES_OK = 8 };
enum { SELECT_EVENT_BITS = 0x11, SELECT_AXIS = 0x12 };
enum { EVENT_KEY = 1, EVENT_RELATIVE = 2, EVENT_ABSOLUTE = 3 };

enum { AXIS_X = 0, AXIS_Y = 1, AXIS_TOUCH_X = 0x35, AXIS_TOUCH_Y = 0x36 };

#define FEATURE_VERSION_1 1U /* bit 32, so bit 0 of the second word */
#define NO_VECTOR 0xFFFFU
#define FIRST_VECTOR 0U /* only means something if the kernel uses MSI-X */
#define DESCRIPTOR_DEVICE_WRITES 2U
#define AVAILABLE_NO_INTERRUPT 1U

typedef struct {
    uint32_t device_feature_select;
    uint32_t device_feature;
    uint32_t driver_feature_select;
    uint32_t driver_feature;
    uint16_t config_msix_vector;
    uint16_t num_queues;
    uint8_t device_status;
    uint8_t config_generation;
    uint16_t queue_select;
    uint16_t queue_size;
    uint16_t queue_msix_vector;
    uint16_t queue_enable;
    uint16_t queue_notify_off;
    uint32_t queue_desc[2];
    uint32_t queue_driver[2];
    uint32_t queue_device[2];
} common_registers_t;
_Static_assert(sizeof(common_registers_t) == 56, "virtio common configuration");

typedef struct {
    uint8_t select;
    uint8_t subsel;
    uint8_t size;
    uint8_t reserved[5];
    uint8_t data[128];
} input_config_t;

/* The memory that the device shares with the driver */
typedef struct {
    struct {
        uint64_t address;
        uint32_t length;
        uint16_t flags;
        uint16_t next;
    } descriptors[BH_VIRTIO_INPUT_EVENTS];
    struct {
        uint16_t flags;
        uint16_t index;
        uint16_t ring[BH_VIRTIO_INPUT_EVENTS];
        uint16_t used_event;
    } available;
    struct {
        uint16_t flags;
        uint16_t index;
        struct {
            uint32_t id;
            uint32_t length;
        } ring[BH_VIRTIO_INPUT_EVENTS];
        uint16_t available_event;
    } used __attribute__((aligned(4)));
    bh_virtio_input_event_t events[BH_VIRTIO_INPUT_EVENTS];
} queue_memory_t;
_Static_assert(sizeof(queue_memory_t) <= BH_VIRTIO_INPUT_DMA_BYTES, "the queue fits in a page");

static bool fits(const bh_virtio_input_place_t *place, uint64_t offset, uint64_t length) {
    return offset <= place->registers_length && length <= place->registers_length - offset;
}

#ifdef BHARAT_HOST_TEST
/* A device of memory cannot see by itself what it was asked */
void bh_test_config_selected(volatile uint8_t *config);
#else
#define bh_test_config_selected(config) ((void)0)
#endif

static uint8_t config_size(volatile input_config_t *config, uint8_t select, uint8_t subsel) {
    config->select = select;
    config->subsel = subsel;
    bh_test_config_selected((volatile uint8_t *)config);
    return config->size;
}

static uint32_t axis_maximum(volatile input_config_t *config, uint8_t axis) {
    if (config_size(config, SELECT_AXIS, axis) < 8U) return 0U;
    uint32_t value = 0U;
    for (uint32_t i = 0; i < 4U; ++i) value |= (uint32_t)config->data[4U + i] << (8U * i);
    return value <= INT32_MAX ? value : 0U;
}

static void set_address(volatile uint32_t registers[2], uint64_t address) {
    registers[0] = (uint32_t)address;
    registers[1] = (uint32_t)(address >> 32);
}

static bool reset(volatile common_registers_t *common, uint64_t (*now)(void)) {
    common->device_status = 0U;
    const uint64_t start = now();
    while (common->device_status != 0U)
        if (now() - start > BH_VIRTIO_INPUT_RESET_NS) return false;
    return true;
}

static bool agree_on_features(volatile common_registers_t *common) {
    common->device_feature_select = 1U;
    if ((common->device_feature & FEATURE_VERSION_1) == 0U) return false;
    common->driver_feature_select = 0U;
    common->driver_feature = 0U;
    common->driver_feature_select = 1U;
    common->driver_feature = FEATURE_VERSION_1;
    common->device_status = STATUS_ACKNOWLEDGE | STATUS_DRIVER | STATUS_FEATURES_OK;
    return (common->device_status & STATUS_FEATURES_OK) != 0U;
}

static void fill_queue(queue_memory_t *memory, uint64_t address, uint16_t size) {
    __builtin_memset(memory, 0, sizeof(*memory));
    for (uint16_t i = 0; i < size; ++i) {
        memory->descriptors[i].address =
            address + offsetof(queue_memory_t, events) + i * sizeof(memory->events[0]);
        memory->descriptors[i].length = sizeof(memory->events[0]);
        memory->descriptors[i].flags = DESCRIPTOR_DEVICE_WRITES;
        memory->available.ring[i] = i;
    }
    memory->available.index = size;
}

bool bh_virtio_input_open(bh_virtio_input_t *input, const bh_virtio_input_place_t *place,
                          uint64_t (*now)(void)) {
    if (!fits(place, place->common_offset, sizeof(common_registers_t)) ||
        !fits(place, place->config_offset, sizeof(input_config_t)) ||
        !fits(place, place->status_offset, 1U) ||
        (place->common_offset & 3U) != 0U || (place->dma_address & 15U) != 0U) return false;
    uint8_t *registers = place->registers;
    volatile common_registers_t *common =
        (volatile common_registers_t *)(void *)(registers + place->common_offset);
    volatile input_config_t *config =
        (volatile input_config_t *)(void *)(registers + place->config_offset);
    *input = (bh_virtio_input_t){.dma = place->dma};

    if (!reset(common, now)) return false;
    common->device_status = STATUS_ACKNOWLEDGE;
    common->device_status = STATUS_ACKNOWLEDGE | STATUS_DRIVER;
    if (!agree_on_features(common)) return false;

    common->config_msix_vector = NO_VECTOR;
    common->queue_select = 0U;
    uint16_t size = common->queue_size;
    if (size > BH_VIRTIO_INPUT_EVENTS) size = BH_VIRTIO_INPUT_EVENTS;
    if (size == 0U || (size & (size - 1U)) != 0U) return false;
    const uint64_t notify =
        place->notify_offset + (uint64_t)common->queue_notify_off * place->notify_multiplier;
    if (!fits(place, notify, sizeof(uint16_t)) || (notify & 1U) != 0U) return false;
    input->notify = (volatile uint16_t *)(void *)(registers + notify);
    input->size = size;
    if (place->status_offset != 0U) input->status = registers + place->status_offset;

    queue_memory_t *memory = place->dma;
    fill_queue(memory, place->dma_address, size);
    memory->available.flags = input->status != NULL ? 0U : AVAILABLE_NO_INTERRUPT;
    bh_device_publish();
    common->queue_size = size;
    common->queue_msix_vector = input->status != NULL ? FIRST_VECTOR : NO_VECTOR;
    set_address(common->queue_desc, place->dma_address + offsetof(queue_memory_t, descriptors));
    set_address(common->queue_driver, place->dma_address + offsetof(queue_memory_t, available));
    set_address(common->queue_device, place->dma_address + offsetof(queue_memory_t, used));
    common->queue_enable = 1U;

    /* The mouse buttons are keys too, so only a device without axes is a keyboard */
    if (config_size(config, SELECT_EVENT_BITS, EVENT_ABSOLUTE) != 0U) {
        input->axis_max[0] = axis_maximum(config, AXIS_TOUCH_X);
        input->axis_max[1] = axis_maximum(config, AXIS_TOUCH_Y);
        input->has_touch = input->axis_max[0] != 0U && input->axis_max[1] != 0U;
        if (!input->has_touch) {
            input->axis_max[0] = axis_maximum(config, AXIS_X);
            input->axis_max[1] = axis_maximum(config, AXIS_Y);
            input->has_pointer = input->axis_max[0] != 0U && input->axis_max[1] != 0U;
        }
    }
    if (config_size(config, SELECT_EVENT_BITS, EVENT_RELATIVE) != 0U) input->has_pointer = true;
    input->has_keys = !input->has_pointer && !input->has_touch &&
                      config_size(config, SELECT_EVENT_BITS, EVENT_KEY) != 0U;

    common->device_status =
        STATUS_ACKNOWLEDGE | STATUS_DRIVER | STATUS_FEATURES_OK | STATUS_DRIVER_OK;
    bh_virtio_input_done(input);
    return true;
}

bool bh_virtio_input_next(bh_virtio_input_t *input, bh_virtio_input_event_t *out) {
    queue_memory_t *memory = input->dma;
    if (input->broken || __atomic_load_n(&memory->used.index, __ATOMIC_ACQUIRE) == input->seen)
        return false;
    const uint32_t id =
        *(volatile uint32_t *)&memory->used.ring[input->seen & (input->size - 1U)].id;
    if (id >= input->size) {
        input->broken = true;
        return false;
    }
    *out = memory->events[id];
    /* The descriptor stays as it is. Only the ring says that the device may use it again. */
    const uint16_t index = memory->available.index;
    memory->available.ring[index & (input->size - 1U)] = (uint16_t)id;
    __atomic_store_n(&memory->available.index, (uint16_t)(index + 1U), __ATOMIC_RELEASE);
    ++input->seen;
    return true;
}

void bh_virtio_input_acknowledge(bh_virtio_input_t *input) {
    if (input->status != NULL) (void)*input->status; /* reading ends the interrupt */
}

void bh_virtio_input_done(bh_virtio_input_t *input) {
    bh_device_publish();
    *input->notify = 0U; /* the number of the queue */
}
