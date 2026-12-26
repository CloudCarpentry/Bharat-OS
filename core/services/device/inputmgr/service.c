#include "service.h"

#include <bharat/uapi/system/memory.h>
#include "inputmgr/inputmgr.h"
#include "virtio_input_queue.h"

#define MAX_DEVICES 4U
#define REGISTERS_MAX (1024U * 1024U)

typedef struct {
    bool open;
    bh_virtio_input_t input;
} device_t;

static struct {
    device_t devices[MAX_DEVICES];
    uint32_t count;
    bh_virtio_input_place_t waiting; /* registers are set, and the queue memory is missing */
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
    if (!has_memory(envelope) || g_service.waiting.registers != NULL || device->reserved != 0U ||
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
        .dma_address = device->dma_address};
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
    device->open = bh_virtio_input_open(&device->input, &place, bh_input_now);
    if (!device->open) {
        bh_input_log("INPUT: DEVICE_FAILED\n");
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }
    if (device->input.has_pointer) bh_input_log("INPUT: POINTER_READY\n");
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

static void read_devices(void) {
    for (uint32_t i = 0; i < g_service.count; ++i) {
        device_t *device = &g_service.devices[i];
        if (!device->open) continue;
        bh_virtio_input_event_t event;
        uint32_t taken = 0;
        /* A device that never stops must not keep the service from answering */
        while (taken < BH_VIRTIO_INPUT_EVENTS && bh_virtio_input_next(&device->input, &event)) {
            ++taken;
            if (event.type == BH_INPUT_EVENT_ABSOLUTE) {
                if (event.code > BH_INPUT_AXIS_Y) continue;
                event.value = scale_axis(&device->input, event.code, event.value);
            } else if (event.type != BH_INPUT_EVENT_KEY && event.type != BH_INPUT_EVENT_RELATIVE) {
                continue;
            }
            (void)bh_inputmgr_enqueue(i, event.type, event.code, event.value);
        }
        if (taken != 0U) bh_virtio_input_done(&device->input);
        if (device->input.broken) {
            device->open = false;
            bh_input_log("INPUT: DEVICE_FAILED\n");
        }
    }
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
