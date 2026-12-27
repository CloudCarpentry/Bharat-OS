#include "virtio_gpu_queue.h"

#include <device_order.h>
#include <stddef.h>

enum { STATUS_ACKNOWLEDGE = 1, STATUS_DRIVER = 2, STATUS_DRIVER_OK = 4, STATUS_FEATURES_OK = 8 };
enum {
    GET_DISPLAY_INFO = 0x100, RESOURCE_CREATE_2D = 0x101, SET_SCANOUT = 0x103,
    RESOURCE_FLUSH = 0x104, TRANSFER_TO_HOST_2D = 0x105, RESOURCE_ATTACH_BACKING = 0x106,
    ANSWER_OK = 0x1100, ANSWER_DISPLAY_INFO = 0x1101
};

#define FEATURE_VERSION_1 1U /* bit 32, so bit 0 of the second word */
#define NO_VECTOR 0xFFFFU
#define DESCRIPTOR_HAS_NEXT 1U
#define DESCRIPTOR_DEVICE_WRITES 2U
#define AVAILABLE_NO_INTERRUPT 1U

#define COMMANDS 2U /* at the same time: copy a part, and show it */
#define QUEUE_SIZE (2U * COMMANDS) /* a command and its answer */
#define FORMAT_XRGB8888 2U /* B8G8R8X8 in the order of the bytes */
#define PICTURE 1U /* the number of our only resource */
#define SCANOUTS 16U
#define BYTES_PER_PIXEL 4U
#define SMALLEST_SIDE 64U
#define LARGEST_SIDE 8192U
#define DEFAULT_WIDTH 1024U
#define DEFAULT_HEIGHT 768U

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
    uint32_t type;
    uint32_t flags;
    uint64_t fence;
    uint32_t context;
    uint32_t reserved;
} header_t;
_Static_assert(sizeof(header_t) == 24, "virtio GPU header");

typedef struct {
    uint32_t x, y, width, height;
} area_t;

typedef struct {
    header_t header;
    union {
        struct {
            uint32_t resource, format, width, height;
        } create;
        struct {
            uint32_t resource, entries;
            uint64_t address;
            uint32_t length, reserved;
        } attach;
        struct {
            area_t area;
            uint32_t scanout, resource;
        } scanout;
        struct {
            area_t area;
            uint64_t offset;
            uint32_t resource, reserved;
        } transfer;
        struct {
            area_t area;
            uint32_t resource, reserved;
        } flush;
    } body;
} command_t;
_Static_assert(sizeof(command_t) == 56, "the longest virtio GPU command");

typedef struct {
    header_t header;
    struct {
        area_t area;
        uint32_t enabled;
        uint32_t flags;
    } displays[SCANOUTS];
} answer_t;
_Static_assert(sizeof(answer_t) == 408, "virtio GPU display information");

/* The memory that the device shares with the driver */
typedef struct {
    struct {
        uint64_t address;
        uint32_t length;
        uint16_t flags;
        uint16_t next;
    } descriptors[QUEUE_SIZE];
    struct {
        uint16_t flags;
        uint16_t index;
        uint16_t ring[QUEUE_SIZE];
        uint16_t used_event;
    } available;
    struct {
        uint16_t flags;
        uint16_t index;
        struct {
            uint32_t id;
            uint32_t length;
        } ring[QUEUE_SIZE];
        uint16_t available_event;
    } used __attribute__((aligned(4)));
    command_t commands[COMMANDS] __attribute__((aligned(8)));
    answer_t answers[COMMANDS];
} queue_memory_t;
_Static_assert(sizeof(queue_memory_t) <= BH_VIRTIO_GPU_QUEUE_BYTES, "the queue fits in its page");

static bool fits(const bh_virtio_gpu_place_t *place, uint64_t offset, uint64_t length) {
    return offset <= place->registers_length && length <= place->registers_length - offset;
}

static void set_address(volatile uint32_t registers[2], uint64_t address) {
    registers[0] = (uint32_t)address;
    registers[1] = (uint32_t)(address >> 32);
}

static bool reset(volatile common_registers_t *common, uint64_t (*now)(void)) {
    common->device_status = 0U;
    const uint64_t start = now();
    while (common->device_status != 0U)
        if (now() - start > BH_VIRTIO_GPU_TIMEOUT_NS) return false;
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

static bool open_queue(bh_virtio_gpu_t *gpu, const bh_virtio_gpu_place_t *place) {
    uint8_t *registers = place->registers;
    volatile common_registers_t *common =
        (volatile common_registers_t *)(void *)(registers + place->common_offset);
    if (!reset(common, gpu->now)) return false;
    common->device_status = STATUS_ACKNOWLEDGE;
    common->device_status = STATUS_ACKNOWLEDGE | STATUS_DRIVER;
    if (!agree_on_features(common)) return false;

    common->config_msix_vector = NO_VECTOR;
    common->queue_select = 0U; /* the queue for commands. The one for the cursor stays off */
    if (common->queue_size < QUEUE_SIZE) return false;
    const uint64_t notify =
        place->notify_offset + (uint64_t)common->queue_notify_off * place->notify_multiplier;
    if (!fits(place, notify, sizeof(uint16_t)) || (notify & 1U) != 0U) return false;
    gpu->notify = (volatile uint16_t *)(void *)(registers + notify);

    queue_memory_t *memory = gpu->queue;
    __builtin_memset(memory, 0, sizeof(*memory));
    memory->available.flags = AVAILABLE_NO_INTERRUPT;
    bh_device_publish();
    common->queue_size = QUEUE_SIZE;
    common->queue_msix_vector = NO_VECTOR;
    set_address(common->queue_desc, gpu->queue_address + offsetof(queue_memory_t, descriptors));
    set_address(common->queue_driver, gpu->queue_address + offsetof(queue_memory_t, available));
    set_address(common->queue_device, gpu->queue_address + offsetof(queue_memory_t, used));
    common->queue_enable = 1U;
    common->device_status =
        STATUS_ACKNOWLEDGE | STATUS_DRIVER | STATUS_FEATURES_OK | STATUS_DRIVER_OK;
    return true;
}

static command_t *new_command(bh_virtio_gpu_t *gpu, uint32_t slot, uint32_t type) {
    queue_memory_t *memory = gpu->queue;
    memory->commands[slot] = (command_t){.header = {.type = type}};
    memory->answers[slot].header.type = 0U;
    return &memory->commands[slot];
}

/* Hands the commands in the first count slots to the device */
static void send(bh_virtio_gpu_t *gpu, uint32_t count) {
    queue_memory_t *memory = gpu->queue;
    uint16_t index = memory->available.index;
    for (uint32_t slot = 0; slot < count; ++slot) {
        const uint16_t first = (uint16_t)(2U * slot);
        memory->descriptors[first].address =
            gpu->queue_address + offsetof(queue_memory_t, commands) + slot * sizeof(command_t);
        memory->descriptors[first].length = sizeof(command_t);
        memory->descriptors[first].flags = DESCRIPTOR_HAS_NEXT;
        memory->descriptors[first].next = (uint16_t)(first + 1U);
        memory->descriptors[first + 1U].address =
            gpu->queue_address + offsetof(queue_memory_t, answers) + slot * sizeof(answer_t);
        memory->descriptors[first + 1U].length = sizeof(answer_t);
        memory->descriptors[first + 1U].flags = DESCRIPTOR_DEVICE_WRITES;
        memory->available.ring[index++ & (QUEUE_SIZE - 1U)] = first;
    }
    gpu->waiting_for = count;
    gpu->asked_ns = gpu->now();
    bh_device_publish(); /* the picture and the commands before the index */
    __atomic_store_n(&memory->available.index, index, __ATOMIC_RELEASE);
    bh_device_publish();
    *gpu->notify = 0U; /* the number of the queue */
}

bool bh_virtio_gpu_is_ready(bh_virtio_gpu_t *gpu) {
    if (gpu->broken) return false;
    if (gpu->waiting_for == 0U) return true;
    const queue_memory_t *memory = gpu->queue;
    const uint16_t done =
        (uint16_t)(__atomic_load_n(&memory->used.index, __ATOMIC_ACQUIRE) - gpu->answered);
    if (done < gpu->waiting_for) {
        gpu->broken = gpu->now() - gpu->asked_ns > BH_VIRTIO_GPU_TIMEOUT_NS;
        return false;
    }
    if (done > gpu->waiting_for) gpu->broken = true;
    for (uint32_t slot = 0; slot < gpu->waiting_for; ++slot) {
        const uint32_t expected = memory->commands[slot].header.type == GET_DISPLAY_INFO
                                      ? ANSWER_DISPLAY_INFO : ANSWER_OK;
        if (*(const volatile uint32_t *)&memory->answers[slot].header.type != expected)
            gpu->broken = true;
    }
    gpu->answered = (uint16_t)(gpu->answered + gpu->waiting_for);
    gpu->waiting_for = 0U;
    return !gpu->broken;
}

/* Only while the display is turned on. It ends after BH_VIRTIO_GPU_TIMEOUT_NS at the latest. */
static bool send_and_wait(bh_virtio_gpu_t *gpu) {
    send(gpu, 1U);
    while (!bh_virtio_gpu_is_ready(gpu))
        if (gpu->broken) return false;
    return true;
}

static bool choose_size(bh_virtio_gpu_t *gpu, uint32_t memory_bytes) {
    (void)new_command(gpu, 0U, GET_DISPLAY_INFO);
    if (!send_and_wait(gpu)) return false;
    const queue_memory_t *memory = gpu->queue;
    const uint32_t width = *(const volatile uint32_t *)&memory->answers[0].displays[0].area.width;
    const uint32_t height = *(const volatile uint32_t *)&memory->answers[0].displays[0].area.height;
    const bool enabled = memory->answers[0].displays[0].enabled != 0U;
    const bool usable = enabled && width >= SMALLEST_SIDE && width <= LARGEST_SIDE &&
                        height >= SMALLEST_SIDE && height <= LARGEST_SIDE &&
                        (uint64_t)width * height * BYTES_PER_PIXEL <= memory_bytes;
    gpu->width = usable ? width : DEFAULT_WIDTH;
    gpu->height = usable ? height : DEFAULT_HEIGHT;
    return (uint64_t)gpu->width * gpu->height * BYTES_PER_PIXEL <= memory_bytes;
}

static bool create_picture(bh_virtio_gpu_t *gpu) {
    command_t *command = new_command(gpu, 0U, RESOURCE_CREATE_2D);
    command->body.create.resource = PICTURE;
    command->body.create.format = FORMAT_XRGB8888;
    command->body.create.width = gpu->width;
    command->body.create.height = gpu->height;
    if (!send_and_wait(gpu)) return false;

    command = new_command(gpu, 0U, RESOURCE_ATTACH_BACKING);
    command->body.attach.resource = PICTURE;
    command->body.attach.entries = 1U;
    command->body.attach.address = gpu->queue_address + BH_VIRTIO_GPU_QUEUE_BYTES;
    command->body.attach.length = gpu->width * gpu->height * BYTES_PER_PIXEL;
    if (!send_and_wait(gpu)) return false;

    command = new_command(gpu, 0U, SET_SCANOUT);
    command->body.scanout.area = (area_t){.width = gpu->width, .height = gpu->height};
    command->body.scanout.resource = PICTURE;
    return send_and_wait(gpu);
}

bool bh_virtio_gpu_open(bh_virtio_gpu_t *gpu, const bh_virtio_gpu_place_t *place, uint64_t (*now)(void)) {
    if (!fits(place, place->common_offset, sizeof(common_registers_t)) ||
        (place->common_offset & 3U) != 0U || (place->dma_address & 15U) != 0U ||
        place->dma_length < BH_VIRTIO_GPU_QUEUE_BYTES) return false;
    *gpu = (bh_virtio_gpu_t){.queue = place->dma, .queue_address = place->dma_address, .now = now,
        .pixels = (uint32_t *)(void *)((uint8_t *)place->dma + BH_VIRTIO_GPU_QUEUE_BYTES)};
    return open_queue(gpu, place) && choose_size(gpu, place->dma_length - BH_VIRTIO_GPU_QUEUE_BYTES) &&
           create_picture(gpu);
}

void bh_virtio_gpu_show(bh_virtio_gpu_t *gpu, uint32_t x, uint32_t y, uint32_t width, uint32_t height) {
    const area_t area = {.x = x, .y = y, .width = width, .height = height};
    command_t *copy = new_command(gpu, 0U, TRANSFER_TO_HOST_2D);
    copy->body.transfer.area = area;
    copy->body.transfer.offset = ((uint64_t)y * gpu->width + x) * BYTES_PER_PIXEL;
    copy->body.transfer.resource = PICTURE;
    command_t *flush = new_command(gpu, 1U, RESOURCE_FLUSH);
    flush->body.flush.area = area;
    flush->body.flush.resource = PICTURE;
    send(gpu, COMMANDS);
}
