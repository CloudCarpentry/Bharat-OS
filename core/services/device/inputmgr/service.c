#include "service.h"

#include <bharat/uapi/system/memory.h>
#include "inputmgr/inputmgr.h"
#include "virtio_input_queue.h"

#define MAX_DEVICES 4U
#define REGISTERS_MAX (1024U * 1024U)

/* Codes of Linux input events */
enum { EVENT_REPORT = 0, TOUCH_SLOT = 0x2F, TOUCH_X = 0x35, TOUCH_Y = 0x36, TOUCH_ID = 0x39 };

typedef struct {
    int32_t x, y;
    int32_t number; /* which the device gave this touch */
    bool down;
} finger_t;

typedef struct {
    bool open;
    bool interrupts; /* otherwise it has to be asked again and again */
    uint32_t registers_cap;
    bh_virtio_input_t input;
    uint32_t finger; /* the one that the next events of a touch screen are about */
    finger_t now[BH_INPUT_TOUCH_FINGERS];
    finger_t told[BH_INPUT_TOUCH_FINGERS]; /* what is in the queue for the reader */
    bool behind;                           /* the queue had no room for all differences */
} device_t;

static struct {
    device_t devices[MAX_DEVICES];
    uint32_t count;
    bh_virtio_input_place_t waiting; /* registers are set, and the queue memory is missing */
    uint32_t waiting_cap;            /* of those registers */
    uint32_t reader_cap; /* 0, or where the reader wants to be told about events */
    bool has_events;     /* there may be some in the queue */
    bool reader_told;    /* and it has not emptied the queue since */
    uint64_t provider; /* the program that gives the devices: the first that did */
    uint64_t reader;   /* the program that reads the events: the first that did */
} g_service;

void bh_input_service_init(void) {
    __builtin_memset(&g_service, 0, sizeof(g_service));
    inputmgr_init();
}

/* True if client is the program in *owner, or the first one that asks */
static bool belongs_to(uint64_t *owner, uint64_t client) {
    if (client == 0U) return false;
    if (*owner == 0U) *owner = client;
    return *owner == client;
}

static bool has_memory(const bh_ipc_receive_envelope_v1_t *envelope) {
    return envelope->authority_cap != 0U &&
           envelope->authority_object_type == BH_IPC_AUTHORITY_TYPE_MEMORY;
}

static bharat_status_t provide_device(const bh_input_service_provide_device_t *device,
                                      const bh_ipc_receive_envelope_v1_t *envelope,
                                      bh_input_answer_t *answer) {
    if (!has_memory(envelope) || g_service.waiting.registers != NULL ||
        device->dma_length < BH_VIRTIO_INPUT_DMA_BYTES || device->registers_length == 0U || device->registers_length > REGISTERS_MAX ||
        g_service.count == MAX_DEVICES) return BHARAT_IPC_STATUS_ERR_INVALID;
    void *registers = NULL;
    if (!bh_input_map(2U * g_service.count, envelope->authority_cap, device->registers_length,
                      &registers)) return BHARAT_IPC_STATUS_ERR_INVALID;
    answer->kept_authority = true;
    g_service.waiting = (bh_virtio_input_place_t){
        .registers = registers, .registers_length = device->registers_length,
        .common_offset = device->common_offset, .notify_offset = device->notify_offset,
        .notify_multiplier = device->notify_multiplier, .config_offset = device->config_offset,
        .status_offset = device->status_offset, .dma_address = device->dma_address};
    g_service.waiting_cap = envelope->authority_cap;
    return BHARAT_IPC_STATUS_OK;
}

static bharat_status_t provide_queue(const bh_ipc_receive_envelope_v1_t *envelope,
                                     bh_input_answer_t *answer) {
    if (!has_memory(envelope) || g_service.waiting.registers == NULL)
        return BHARAT_IPC_STATUS_ERR_INVALID;
    const uint32_t index = g_service.count;
    bh_virtio_input_place_t place = g_service.waiting;
    if (!bh_input_map(2U * index + 1U, envelope->authority_cap, BH_VIRTIO_INPUT_DMA_BYTES,
                      &place.dma)) return BHARAT_IPC_STATUS_ERR_INVALID;
    /* Its places are used up, also when the device does not work */
    answer->kept_authority = true;
    g_service.waiting = (bh_virtio_input_place_t){0};
    ++g_service.count;
    device_t *device = &g_service.devices[index];
    device->registers_cap = g_service.waiting_cap;
    device->open = bh_virtio_input_open(&device->input, &place, bh_input_now);
    if (!device->open) {
        bh_input_log("INPUT: DEVICE_FAILED\n");
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }
    device->interrupts = place.status_offset != 0U && bh_input_ask_interrupt(device->registers_cap);
    if (!device->interrupts) bh_input_log("INPUT: DEVICE_WITHOUT_INTERRUPT\n");
    if (device->input.has_pointer) bh_input_log("INPUT: POINTER_READY\n");
    if (device->input.has_touch) bh_input_log("INPUT: TOUCH_READY\n");
    if (device->input.has_keys) bh_input_log("INPUT: KEYBOARD_READY\n");
    return BHARAT_IPC_STATUS_OK;
}

/* Every pointer reports the same range, so a reader need not know the device */
static int32_t scale_axis(const bh_virtio_input_t *input, uint16_t axis, int32_t value) {
    const uint32_t max = input->axis_max[axis];
    if (value <= 0 || max == 0U) return 0;
    if ((uint32_t)value >= max) return BH_INPUT_ABSOLUTE_MAX;
    return (int32_t)((uint64_t)(uint32_t)value * BH_INPUT_ABSOLUTE_MAX / max);
}

static bool tell_touch(uint32_t device, uint32_t finger, uint32_t part, int32_t value) {
    return bh_inputmgr_enqueue(device, BH_INPUT_EVENT_TOUCH, BH_INPUT_TOUCH_CODE(finger, part),
                               value) == 0;
}

/* Puts the differences into the queue. What does not fit is still a difference next time, so
 * the reader never believes that a finger stays down for ever. */
static void tell_fingers(uint32_t index) {
    device_t *device = &g_service.devices[index];
    device->behind = true;
    for (uint32_t i = 0; i < BH_INPUT_TOUCH_FINGERS; ++i) {
        const finger_t *now = &device->now[i];
        finger_t *told = &device->told[i];
        if (now->x != told->x && !tell_touch(index, i, BH_INPUT_TOUCH_X, now->x)) return;
        told->x = now->x;
        if (now->y != told->y && !tell_touch(index, i, BH_INPUT_TOUCH_Y, now->y)) return;
        told->y = now->y;
        if (now->down != told->down &&
            !tell_touch(index, i, BH_INPUT_TOUCH_DOWN, now->down ? 1 : 0)) return;
        told->down = now->down;
    }
    device->behind = false;
}

/* The device names the finger first, and says at the end that the picture is complete */
static void take_touch(uint32_t index, const bh_virtio_input_event_t *event) {
    device_t *device = &g_service.devices[index];
    if (event->type == EVENT_REPORT) {
        tell_fingers(index);
        return;
    }
    if (event->type != BH_INPUT_EVENT_ABSOLUTE) return; /* the buttons say nothing new */
    if (event->code == TOUCH_SLOT) {
        device->finger = event->value < 0 ? BH_INPUT_TOUCH_FINGERS : (uint32_t)event->value;
        return;
    }
    if (device->finger >= BH_INPUT_TOUCH_FINGERS) return;
    finger_t *finger = &device->now[device->finger];
    if (event->code == TOUCH_ID) {
        if (finger->down && event->value >= 0 && event->value != finger->number) {
            /* Another touch already: the device had no room to say that the last one ended */
            finger->down = false;
            tell_fingers(index);
        }
        finger->number = event->value;
        finger->down = event->value >= 0;
    }
    if (event->code == TOUCH_X) finger->x = scale_axis(&device->input, 0U, event->value);
    if (event->code == TOUCH_Y) finger->y = scale_axis(&device->input, 1U, event->value);
}

static void lift_fingers(uint32_t index) {
    device_t *device = &g_service.devices[index];
    for (uint32_t i = 0; i < BH_INPUT_TOUCH_FINGERS; ++i) device->now[i].down = false;
    tell_fingers(index);
}

static void read_devices(void) {
    for (uint32_t i = 0; i < g_service.count; ++i) {
        device_t *device = &g_service.devices[i];
        if (device->behind) tell_fingers(i);
        if (!device->open) continue;
        bh_virtio_input_event_t event;
        uint32_t taken = 0;
        /* A device that never stops must not keep the service from answering */
        while (taken < BH_VIRTIO_INPUT_EVENTS && bh_virtio_input_next(&device->input, &event)) {
            ++taken;
            if (device->input.has_touch) {
                take_touch(i, &event);
                continue;
            }
            if (event.type == BH_INPUT_EVENT_ABSOLUTE) {
                if (event.code > BH_INPUT_AXIS_Y) continue;
                event.value = scale_axis(&device->input, event.code, event.value);
            } else if (event.type != BH_INPUT_EVENT_KEY && event.type != BH_INPUT_EVENT_RELATIVE) {
                continue;
            }
            (void)bh_inputmgr_enqueue(i, event.type, event.code, event.value);
        }
        if (taken != 0U) {
            bh_virtio_input_done(&device->input);
            g_service.has_events = true;
        }
        if (device->input.broken) {
            device->open = false;
            lift_fingers(i);
            bh_input_log("INPUT: DEVICE_FAILED\n");
        }
    }
}

void bh_input_service_interrupted(void) {
    for (uint32_t i = 0; i < g_service.count; ++i) {
        device_t *device = &g_service.devices[i];
        if (!device->open || !device->interrupts) continue;
        /* First these two, so that an event that comes while the others are read interrupts again */
        bh_virtio_input_acknowledge(&device->input);
        device->interrupts = bh_input_ask_interrupt(device->registers_cap);
    }
    read_devices();
}

bool bh_input_service_tick(void) {
    if (g_service.reader_cap == 0U) return false; /* the reader asks by itself */
    bool ask_again = false;
    for (uint32_t i = 0; i < g_service.count; ++i)
        ask_again |= g_service.devices[i].open && !g_service.devices[i].interrupts;
    if (ask_again) read_devices();
    if (g_service.has_events && !g_service.reader_told)
        g_service.reader_told = bh_input_tell_reader(g_service.reader_cap);
    return ask_again || (g_service.has_events && !g_service.reader_told);
}

static bharat_status_t notify_reader(const bh_ipc_receive_envelope_v1_t *envelope,
                                     bh_input_answer_t *answer) {
    if (envelope->authority_cap == 0U || g_service.reader_cap != 0U ||
        envelope->authority_object_type != BH_IPC_AUTHORITY_TYPE_ENDPOINT)
        return BHARAT_IPC_STATUS_ERR_INVALID;
    g_service.reader_cap = envelope->authority_cap;
    answer->kept_authority = true;
    return BHARAT_IPC_STATUS_OK;
}

static bharat_status_t drain(const bh_input_service_drain_request_t *request,
                             bh_input_answer_t *answer) {
    if (request->reserved != 0U || request->max_events == 0U ||
        request->max_events > BH_INPUT_SERVICE_MAX_EVENTS) return BHARAT_IPC_STATUS_ERR_INVALID;
    read_devices();
    bh_input_event_t events[BH_INPUT_SERVICE_MAX_EVENTS];
    const int count = bh_inputmgr_drain(events, (int)request->max_events);
    for (int i = 0; i < count; ++i)
        answer->response.events[i] = (bh_input_service_event_t){
            .type = events[i].type, .code = events[i].code, .value = events[i].value};
    answer->response.event_count = (uint32_t)count;
    if ((uint32_t)count < request->max_events) g_service.has_events = g_service.reader_told = false;
    answer->size = sizeof(answer->response);
    return BHARAT_IPC_STATUS_OK;
}

void bh_input_service_serve(const bharat_ipc_msg_header_t *header,
                            const bh_input_request_t *request,
                            const bh_ipc_receive_envelope_v1_t *envelope,
                            bh_input_answer_t *answer) {
    *answer = (bh_input_answer_t){.status = BHARAT_IPC_STATUS_ERR_INVALID};
    if (header->service_id != BHARAT_SERVICE_INPUTMGR_V1 ||
        header->interface_version != BH_INPUT_SERVICE_INTERFACE_VERSION) return;
    const uint64_t client = envelope->sender_process_object_id;
    switch (header->opcode) {
    case BH_INPUT_SERVICE_OP_DRAIN:
        /* Whoever reads the keys learns what is typed, so there is one reader */
        if (header->payload_size == sizeof(request->drain) && envelope->authority_cap == 0U &&
            belongs_to(&g_service.reader, client))
            answer->status = drain(&request->drain, answer);
        break;
    case BH_INPUT_SERVICE_OP_NOTIFY_READER:
        if (header->payload_size == 0U && belongs_to(&g_service.reader, client))
            answer->status = notify_reader(envelope, answer);
        break;
    case BH_INPUT_SERVICE_OP_PROVIDE_DEVICE:
        if (header->payload_size == sizeof(request->device) &&
            belongs_to(&g_service.provider, client))
            answer->status = provide_device(&request->device, envelope, answer);
        break;
    case BH_INPUT_SERVICE_OP_PROVIDE_QUEUE:
        if (header->payload_size == 0U && belongs_to(&g_service.provider, client))
            answer->status = provide_queue(envelope, answer);
        break;
    default: break;
    }
}
