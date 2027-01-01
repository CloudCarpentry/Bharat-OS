/* The input service with a device made of memory: who may use it, and what it does with events. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "inputmgr/inputmgr.h"
#include "service.h"
#include "virtio_input_queue.h"

#define INIT 7U
#define DESKTOP 8U
#define OTHER 9U
#define REGISTERS_CAP 0x10001U
#define QUEUE_CAP 0x10002U
#define DMA_ADDRESS 0x123456000ULL
#define COMMON 0x100U
#define NOTIFY 0x200U
#define CONFIG 0x300U
#define STATUS 0x400U
#define READER_CAP 0x10003U
#define AVAILABLE 1024U /* after 64 descriptors */
#define USED 1160U
#define EVENTS 1680U

static uint32_t g_registers[1024];
static uint64_t g_queue[512];
static uint8_t *const g_dma = (uint8_t *)g_queue;
static bool g_no_mapping;
static uint32_t g_offered_cap;
static bh_input_answer_t g_answer;
static char g_log[256];
static uint64_t g_clock;
static bool g_touch_screen;

bool bh_input_map(uint32_t place, uint32_t cap, uint64_t length, void **out) {
    assert(place < 8U && length == 4096U && cap == (place % 2U == 0U ? REGISTERS_CAP : QUEUE_CAP));
    if (g_no_mapping) return false;
    *out = place % 2U == 0U ? (void *)g_registers : (void *)g_queue;
    return true;
}
static bool g_no_interrupt, g_reader_is_full;
static uint32_t g_asked, g_told;
bool bh_input_ask_interrupt(uint32_t registers_cap) {
    assert(registers_cap == REGISTERS_CAP);
    ++g_asked;
    return !g_no_interrupt;
}
bool bh_input_tell_reader(uint32_t reader_cap) {
    assert(reader_cap == READER_CAP);
    if (g_reader_is_full) return false;
    ++g_told;
    return true;
}
uint64_t bh_input_now(void) { return g_clock += 1000000U; }
void bh_input_log(const char *line) { strcat(g_log, line); }

/* A tablet has the axes 0 and 1, and a touch screen those of several fingers */
void bh_test_config_selected(volatile uint8_t *config) {
    const bool touch_axis = config[0] == 0x12U && config[1] >= 0x2FU;
    const bool first_axis = config[0] == 0x12U && config[1] < 2U;
    const bool relative = config[0] == 0x11U && config[1] == 2U;
    const bool missing = g_touch_screen ? first_axis || relative : touch_axis;
    config[2] = missing ? 0U : 20U;
}

static bharat_status_t ask(uint64_t client, uint32_t opcode, const void *payload, uint32_t size) {
    const bharat_ipc_msg_header_t header = {.service_id = BHARAT_SERVICE_INPUTMGR_V1,
        .interface_version = BH_INPUT_SERVICE_INTERFACE_VERSION, .opcode = opcode,
        .payload_size = size};
    const bh_ipc_receive_envelope_v1_t envelope = {.sender_process_object_id = client,
        .authority_cap = g_offered_cap,
        .authority_object_type = g_offered_cap != 0U ? BH_IPC_AUTHORITY_TYPE_MEMORY : 0U};
    bh_input_request_t request = {0};
    if (size != 0U) memcpy(&request, payload, size);
    bh_input_service_serve(&header, &request, &envelope, &g_answer);
    return g_answer.status;
}

static bharat_status_t drain(uint64_t client, uint32_t events) {
    const bh_input_service_drain_request_t request = {.max_events = events};
    return ask(client, BH_INPUT_SERVICE_OP_DRAIN, &request, sizeof(request));
}

static uint16_t *half(uint32_t offset) { return (uint16_t *)(void *)(g_dma + offset); }
static uint32_t *word(uint32_t offset) { return (uint32_t *)(void *)(g_dma + offset); }

/* What the device does for one event */
static void send(uint16_t type, uint16_t code, int32_t value) {
    static uint16_t taken;
    const uint16_t used = *half(USED + 2U);
    if (used == 0U) taken = 0U;
    assert(*half(AVAILABLE + 2U) != taken); /* the driver left room */
    const uint16_t id = *half(AVAILABLE + 4U + 2U * (taken++ % 64U));
    uint64_t address;
    memcpy(&address, g_dma + 16U * id, sizeof(address));
    const bh_virtio_input_event_t event = {.type = type, .code = code, .value = value};
    assert(address >= DMA_ADDRESS + EVENTS && address + sizeof(event) <= DMA_ADDRESS + 4096U);
    memcpy(g_dma + (address - DMA_ADDRESS), &event, sizeof(event));
    *word(USED + 4U + 8U * (used % 64U)) = id;
    *half(USED + 2U) = (uint16_t)(used + 1U);
}

static bh_input_service_provide_device_t device(void) {
    return (bh_input_service_provide_device_t){.registers_length = 4096U,
        .dma_address = DMA_ADDRESS, .common_offset = COMMON, .notify_offset = NOTIFY,
        .notify_multiplier = 4U, .config_offset = CONFIG, .dma_length = 4096U};
}

static void reset_device(void) {
    uint8_t *registers = (uint8_t *)g_registers;
    memset(g_registers, 0, sizeof(g_registers));
    memset(g_queue, 0xA5, sizeof(g_queue));
    g_registers[(COMMON + 4U) / 4U] = 1U;               /* VERSION_1 */
    *(uint16_t *)(void *)(registers + COMMON + 24U) = 64U; /* queue size */
    *(uint16_t *)(void *)(registers + COMMON + 30U) = 3U;  /* queue_notify_off */
    registers[CONFIG + 8U + 4U] = 0xFFU;                /* axes go to 0x7FFF */
    registers[CONFIG + 8U + 5U] = 0x7FU;
    g_log[0] = '\0';
}

static bharat_status_t provide(uint64_t client, const bh_input_service_provide_device_t *what) {
    g_offered_cap = REGISTERS_CAP;
    const bharat_status_t status =
        ask(client, BH_INPUT_SERVICE_OP_PROVIDE_DEVICE, what, sizeof(*what));
    assert(g_answer.kept_authority == (status == BHARAT_IPC_STATUS_OK));
    g_offered_cap = 0U;
    return status;
}

static bharat_status_t provide_queue(uint64_t client) {
    g_offered_cap = QUEUE_CAP;
    const bharat_status_t status = ask(client, BH_INPUT_SERVICE_OP_PROVIDE_QUEUE, NULL, 0U);
    g_offered_cap = 0U;
    return status;
}

static void check_devices_are_refused(void) {
    bh_input_service_init();
    reset_device();
    bh_input_service_provide_device_t bad = device();
    assert(provide_queue(INIT) != 0); /* no device before it */
    assert(ask(INIT, BH_INPUT_SERVICE_OP_PROVIDE_DEVICE, &bad, sizeof(bad)) != 0); /* no memory */
    bad.dma_length = 2048U;
    assert(provide(INIT, &bad) != 0);
    bad = device();
    bad.registers_length = 0U;
    assert(provide(INIT, &bad) != 0);
    bad = device();
    assert(provide(OTHER, &bad) != 0); /* init was first */
    g_no_mapping = true;
    assert(provide(INIT, &bad) != 0);
    g_no_mapping = false;

    /* Offsets outside of the registers, and a device that is not virtio 1 */
    bad.config_offset = 4096U - 100U;
    assert(provide(INIT, &bad) == 0 && provide(INIT, &bad) != 0);
    assert(provide_queue(INIT) != 0 && g_answer.kept_authority);
    bad = device();
    bad.notify_multiplier = 4096U;
    assert(provide(INIT, &bad) == 0 && provide_queue(INIT) != 0);
    reset_device();
    g_registers[(COMMON + 4U) / 4U] = 0U;
    bad = device();
    assert(provide(INIT, &bad) == 0 && provide_queue(INIT) != 0);
    assert(strcmp(g_log, "INPUT: DEVICE_FAILED\n") == 0);
    assert(drain(DESKTOP, 8U) == 0 && g_answer.response.event_count == 0U);
}

static void open_device(void) {
    bh_input_service_init();
    reset_device();
    const bh_input_service_provide_device_t good = device();
    assert(provide(INIT, &good) == 0 && provide_queue(INIT) == 0 && g_answer.kept_authority);
    assert(strcmp(g_log, "INPUT: DEVICE_WITHOUT_INTERRUPT\nINPUT: POINTER_READY\n") == 0);
    const uint8_t *registers = (const uint8_t *)g_registers;
    uint64_t address[3];
    memcpy(address, registers + COMMON + 32U, sizeof(address));
    assert(address[0] == DMA_ADDRESS && address[1] == DMA_ADDRESS + AVAILABLE &&
           address[2] == DMA_ADDRESS + USED);
    assert(registers[COMMON + 20U] == 15U && *half(AVAILABLE + 2U) == 64U);
}

static void check_readers(void) {
    assert(drain(DESKTOP, 0U) != 0 && drain(DESKTOP, 9U) != 0);
    assert(drain(DESKTOP, 8U) == 0 && g_answer.size == sizeof(g_answer.response));
    assert(drain(OTHER, 8U) != 0 && g_answer.size == 0U); /* only one program reads the keys */
    assert(drain(0U, 8U) != 0);
    assert(ask(DESKTOP, 99U, NULL, 0U) != 0);
}

static void check_event(uint32_t index, uint16_t type, uint16_t code, int32_t value) {
    const bh_input_service_event_t *event = &g_answer.response.events[index];
    assert(event->type == type && event->code == code && event->value == value);
}

static void check_events(void) {
    /* Movement is merged up to a button, and synchronisation and other axes are dropped */
    send(3U, 0U, 100);
    send(3U, 1U, 200);
    send(0U, 0U, 0);
    send(3U, 0U, 0x7FFF);
    send(3U, 1U, 0x9000);
    send(3U, 8U, 5);
    send(1U, 0x110U, 1);
    send(3U, 0U, -5);
    send(1U, 0x110U, 0);
    assert(drain(DESKTOP, 8U) == 0 && g_answer.response.event_count == 5U);
    check_event(0U, 3U, 0U, BH_INPUT_ABSOLUTE_MAX);
    check_event(1U, 3U, 1U, BH_INPUT_ABSOLUTE_MAX);
    check_event(2U, 1U, 0x110U, 1);
    check_event(3U, 3U, 0U, 0);
    check_event(4U, 1U, 0x110U, 0);

    send(2U, 0U, INT32_MAX);
    send(2U, 1U, -3);
    send(2U, 0U, 10);
    assert(drain(DESKTOP, 8U) == 0 && g_answer.response.event_count == 2U);
    check_event(0U, 2U, 0U, INT32_MAX);
    check_event(1U, 2U, 1U, -3);

    /* Many times around the ring, and more events than one answer holds */
    for (uint32_t round = 0; round < 30U; ++round) {
        for (uint16_t key = 0; key < 10U; ++key) send(1U, key, 1);
        assert(drain(DESKTOP, 8U) == 0 && g_answer.response.event_count == 8U);
        check_event(7U, 1U, 7U, 1);
        assert(drain(DESKTOP, 8U) == 0 && g_answer.response.event_count == 2U);
        check_event(1U, 1U, 9U, 1);
    }

    /* A device that names a buffer it does not have is not asked again */
    g_log[0] = '\0';
    const uint16_t used = *half(USED + 2U);
    *word(USED + 4U + 8U * (used % 64U)) = 64U;
    *half(USED + 2U) = (uint16_t)(used + 1U);
    assert(drain(DESKTOP, 8U) == 0 && g_answer.response.event_count == 0U);
    assert(strcmp(g_log, "INPUT: DEVICE_FAILED\n") == 0);
}

static void touch(int32_t slot, int32_t id, int32_t x, int32_t y) {
    send(3U, 0x2FU, slot);
    send(3U, 0x39U, id);
    if (id >= 0) {
        send(3U, 0x35U, x);
        send(3U, 0x36U, y);
    }
}

static void check_touch(void) {
    g_touch_screen = true;
    bh_input_service_init();
    reset_device();
    const bh_input_service_provide_device_t good = device();
    assert(provide(INIT, &good) == 0 && provide_queue(INIT) == 0);
    assert(strcmp(g_log, "INPUT: DEVICE_WITHOUT_INTERRUPT\nINPUT: TOUCH_READY\n") == 0);

    /* The device says that a finger is there before it says where. Nothing is told before the
     * picture is complete, and then the position comes first. */
    touch(0, 5, 0x7FFF, 0);
    send(1U, 0x14AU, 1);
    assert(drain(DESKTOP, 8U) == 0 && g_answer.response.event_count == 0U);
    touch(1, 6, -1, 0x7FFF);
    send(0U, 0U, 0);
    assert(drain(DESKTOP, 8U) == 0 && g_answer.response.event_count == 4U);
    check_event(0U, 0x100U, BH_INPUT_TOUCH_CODE(0U, BH_INPUT_TOUCH_X), BH_INPUT_ABSOLUTE_MAX);
    check_event(1U, 0x100U, BH_INPUT_TOUCH_CODE(0U, BH_INPUT_TOUCH_DOWN), 1);
    check_event(2U, 0x100U, BH_INPUT_TOUCH_CODE(1U, BH_INPUT_TOUCH_Y), BH_INPUT_ABSOLUTE_MAX);
    check_event(3U, 0x100U, BH_INPUT_TOUCH_CODE(1U, BH_INPUT_TOUCH_DOWN), 1);

    /* Of several movements the last one is enough, for each finger */
    for (int32_t x = 1; x <= 0x4000; x *= 2) {
        send(3U, 0x2FU, 0);
        send(3U, 0x35U, x);
        send(3U, 0x2FU, 1);
        send(3U, 0x35U, x / 2);
        send(0U, 0U, 0);
        if (x == 0x100) assert(drain(DESKTOP, 8U) == 0 && g_answer.response.event_count == 2U);
    }
    assert(drain(DESKTOP, 8U) == 0 && g_answer.response.event_count == 2U);
    check_event(0U, 0x100U, BH_INPUT_TOUCH_CODE(0U, BH_INPUT_TOUCH_X), 32768);
    check_event(1U, 0x100U, BH_INPUT_TOUCH_CODE(1U, BH_INPUT_TOUCH_X), 16384);

    /* A touch with another number begins, so the last one has ended, also if nobody said so */
    touch(0, 5, 0x4000, 0);
    send(0U, 0U, 0);
    assert(drain(DESKTOP, 8U) == 0 && g_answer.response.event_count == 0U);
    touch(0, 9, 0x4000, 0);
    send(0U, 0U, 0);
    assert(drain(DESKTOP, 8U) == 0 && g_answer.response.event_count == 2U);
    check_event(0U, 0x100U, BH_INPUT_TOUCH_CODE(0U, BH_INPUT_TOUCH_DOWN), 0);
    check_event(1U, 0x100U, BH_INPUT_TOUCH_CODE(0U, BH_INPUT_TOUCH_DOWN), 1);

    /* Fingers that cannot exist change nothing */
    touch(10, 7, 5, 5);
    touch(-1, 7, 5, 5);
    touch(1, -1, 0, 0);
    send(0U, 0U, 0);
    assert(drain(DESKTOP, 8U) == 0 && g_answer.response.event_count == 1U);
    check_event(0U, 0x100U, BH_INPUT_TOUCH_CODE(1U, BH_INPUT_TOUCH_DOWN), 0);

    /* The queue is full, and still the reader learns in the end that the finger was lifted */
    for (uint32_t i = 0; i < 300U; ++i) assert(bh_inputmgr_enqueue(3U, 1U, 30U, 1) == 0 || i >= 256U);
    touch(0, -1, 0, 0);
    send(0U, 0U, 0);
    for (uint32_t i = 0; i < 32U; ++i)
        assert(drain(DESKTOP, 8U) == 0 && g_answer.response.event_count == 8U);
    assert(drain(DESKTOP, 8U) == 0 && g_answer.response.event_count == 1U);
    check_event(0U, 0x100U, BH_INPUT_TOUCH_CODE(0U, BH_INPUT_TOUCH_DOWN), 0);

    /* A device that breaks lifts its fingers */
    touch(2, 8, 1, 1);
    send(0U, 0U, 0);
    assert(drain(DESKTOP, 8U) == 0 && g_answer.response.event_count == 3U);
    const uint16_t used = *half(USED + 2U);
    *word(USED + 4U + 8U * (used % 64U)) = 64U;
    *half(USED + 2U) = (uint16_t)(used + 1U);
    assert(drain(DESKTOP, 8U) == 0 && g_answer.response.event_count == 1U);
    check_event(0U, 0x100U, BH_INPUT_TOUCH_CODE(2U, BH_INPUT_TOUCH_DOWN), 0);
}

static bharat_status_t want_to_be_told(uint64_t client, uint32_t cap, uint32_t type) {
    const bharat_ipc_msg_header_t header = {.service_id = BHARAT_SERVICE_INPUTMGR_V1,
        .interface_version = BH_INPUT_SERVICE_INTERFACE_VERSION,
        .opcode = BH_INPUT_SERVICE_OP_NOTIFY_READER};
    const bh_ipc_receive_envelope_v1_t envelope = {.sender_process_object_id = client,
        .authority_cap = cap, .authority_object_type = type};
    const bh_input_request_t request = {0};
    bh_input_service_serve(&header, &request, &envelope, &g_answer);
    assert(g_answer.kept_authority == (g_answer.status == 0));
    return g_answer.status;
}

/* Nobody has to ask a device again and again, and the reader is told once until it has read all */
static void check_interrupts(void) {
    g_touch_screen = false;
    bh_input_service_init();
    reset_device();
    bh_input_service_provide_device_t good = device();
    good.status_offset = STATUS;
    g_asked = g_told = 0U;
    assert(provide(INIT, &good) == 0 && provide_queue(INIT) == 0 && g_asked == 1U);
    assert(strstr(g_log, "WITHOUT_INTERRUPT") == NULL);
    assert(!bh_input_service_tick());

    assert(drain(DESKTOP, 8U) == 0);
    assert(want_to_be_told(OTHER, READER_CAP, BH_IPC_AUTHORITY_TYPE_ENDPOINT) != 0);
    assert(want_to_be_told(DESKTOP, READER_CAP, BH_IPC_AUTHORITY_TYPE_MEMORY) != 0);
    assert(want_to_be_told(DESKTOP, 0U, 0U) != 0);
    assert(want_to_be_told(DESKTOP, READER_CAP, BH_IPC_AUTHORITY_TYPE_ENDPOINT) == 0);
    assert(want_to_be_told(DESKTOP, READER_CAP, BH_IPC_AUTHORITY_TYPE_ENDPOINT) != 0);
    assert(!bh_input_service_tick() && g_told == 0U);

    for (uint16_t key = 0; key < 10U; ++key) send(1U, key, 1);
    bh_input_service_interrupted();
    assert(g_asked == 2U && !bh_input_service_tick() && g_told == 1U);
    send(1U, 10U, 1);
    bh_input_service_interrupted();
    assert(!bh_input_service_tick() && g_told == 1U);
    assert(drain(DESKTOP, 8U) == 0 && g_answer.response.event_count == 8U);
    assert(!bh_input_service_tick() && g_told == 1U); /* it knows that there are more */
    assert(drain(DESKTOP, 8U) == 0 && g_answer.response.event_count == 3U);
    bh_input_service_interrupted(); /* for nothing */
    assert(!bh_input_service_tick() && g_told == 1U);

    /* A reader that has no room is told later */
    send(1U, 1U, 1);
    bh_input_service_interrupted();
    g_reader_is_full = true;
    assert(bh_input_service_tick() && g_told == 1U);
    g_reader_is_full = false;
    assert(!bh_input_service_tick() && g_told == 2U);
    assert(drain(DESKTOP, 8U) == 0 && g_answer.response.event_count == 1U);

    /* The interrupt is lost, so the service has to ask the device */
    g_no_interrupt = true;
    send(1U, 2U, 1);
    bh_input_service_interrupted();
    assert(bh_input_service_tick() && g_told == 3U);
    assert(drain(DESKTOP, 8U) == 0 && g_answer.response.event_count == 1U);
    send(1U, 3U, 1);
    assert(bh_input_service_tick() && g_told == 4U);

    /* And one that never had any */
    bh_input_service_init();
    reset_device();
    assert(provide(INIT, &good) == 0 && provide_queue(INIT) == 0);
    assert(strstr(g_log, "INPUT: DEVICE_WITHOUT_INTERRUPT\n") != NULL);
    g_no_interrupt = false;
}

int main(void) {
    check_devices_are_refused();
    open_device();
    check_readers();
    check_events();
    check_touch();
    check_interrupts();
    puts("The input service passes the events of its devices to one program");
    return 0;
}
