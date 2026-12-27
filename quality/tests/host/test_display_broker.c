/* What the display broker allows, with memory of this program instead of shared memory. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "broker.h"
#include "fake_virtio_gpu.h"
#include "windows.h"
#include <bharat/uapi/display/display_v2.h>
#include <bharat/uapi/system/memory.h>

#define INIT 1U
#define DESKTOP 2U
#define OTHER 3U
#define WIDTH 200U
#define HEIGHT 150U
#define STEP 210U /* pixels from row to row: wider than the screen */
#define SCREEN_CAP 77U
#define SCREEN_LENGTH (STEP * HEIGHT * 4U)
#define REGISTERS_CAP 78U
#define GPU_MEMORY_CAP 79U

static uint32_t g_screen[STEP * HEIGHT];
static uint32_t g_pixels[BH_MEMORY_MAX_LENGTH / 4U];
static uint32_t g_contents[BH_WINDOWS_MAX][WIDTH * HEIGHT];
static bool g_has_content[BH_WINDOWS_MAX], g_has_buffer[BH_WINDOWS_MAX];
static bool g_no_memory, g_no_content, g_no_mapping;
static uint32_t g_ended_cap, g_closed_lives;
static bh_input_service_event_t g_input[64];
static uint32_t g_input_count, g_input_first;
static uint64_t g_now = 1U;
static char g_log[128];

bool bh_broker_buffer_open(uint32_t slot, uint64_t length, uint32_t *out_cap, const void **out) {
    assert(slot < BH_WINDOWS_MAX && !g_has_buffer[slot]);
    assert(length % 4096U == 0U && length <= BH_MEMORY_MAX_LENGTH);
    if (g_no_memory) return false;
    g_has_buffer[slot] = true;
    *out_cap = 100U + slot;
    *out = g_pixels;
    return true;
}
void bh_broker_buffer_close(uint32_t slot, uint32_t cap, uint64_t length) {
    assert(g_has_buffer[slot] && cap == 100U + slot && length == 4096U);
    g_has_buffer[slot] = false;
}
uint32_t *bh_broker_content_open(uint32_t slot, uint64_t length) {
    assert(slot < BH_WINDOWS_MAX && !g_has_content[slot] && length <= sizeof(g_contents[slot]));
    if (g_no_content) return NULL;
    memset(g_contents[slot], 0, sizeof(g_contents[slot]));
    g_has_content[slot] = true;
    return g_contents[slot];
}
void bh_broker_content_close(uint32_t slot) {
    assert(g_has_content[slot]);
    g_has_content[slot] = false;
}
bool bh_broker_map_screen(uint32_t cap, uint64_t length, void **out) {
    if (g_no_mapping) return false;
    if (cap == GPU_MEMORY_CAP) {
        assert(length == GPU_DMA_LENGTH);
        *out = g_gpu.dma;
        return true;
    }
    assert(cap == SCREEN_CAP && length == SCREEN_LENGTH);
    *out = g_screen;
    return true;
}
bool bh_broker_map_gpu_registers(uint32_t cap, uint64_t length, void **out) {
    assert(cap == REGISTERS_CAP && length == sizeof(g_gpu.registers));
    if (g_no_mapping) return false;
    *out = g_gpu.registers;
    return true;
}
bool bh_broker_client_has_ended(uint32_t life_cap) {
    assert(life_cap != 0U);
    return life_cap == g_ended_cap;
}
static uint32_t g_told, g_told_cap;
void bh_broker_tell_client(uint32_t life_cap) {
    ++g_told;
    g_told_cap = life_cap;
}
void bh_broker_close_life(uint32_t life_cap) {
    assert(life_cap != 0U);
    ++g_closed_lives;
}
uint32_t bh_broker_read_input(bh_input_service_event_t *out) {
    uint32_t count = 0;
    while (count < BH_INPUT_SERVICE_MAX_EVENTS && g_input_first < g_input_count)
        out[count++] = g_input[g_input_first++];
    return count;
}
static bool g_has_gpu;
uint64_t bh_broker_now_ns(void) { return g_has_gpu ? gpu_now() : g_now; }
void bh_broker_log(const char *line) {
    assert(strlen(line) < sizeof(g_log));
    strcpy(g_log, line);
}

static bh_broker_answer_t g_answer;
static uint32_t g_offered_cap, g_offered_type = BH_IPC_AUTHORITY_TYPE_MEMORY;

/* The result of the operation. Requests that the broker does not even read end the test. */
static uint32_t ask(uint64_t client, uint32_t opcode, const void *request, uint32_t size) {
    const bharat_ipc_msg_header_t header = {.header_version = BHARAT_IPC_HEADER_VERSION_V1,
        .service_id = BH_DISPLAY_BROKER_SERVICE_ID, .interface_version = BH_DISPLAY_BROKER_VERSION,
        .opcode = opcode, .payload_size = size};
    const bh_ipc_receive_envelope_v1_t envelope = {
        .valid_fields = BH_IPC_ENVELOPE_F_SENDER_PROCESS_OBJECT,
        .sender_process_object_id = client, .authority_cap = g_offered_cap,
        .authority_object_type = g_offered_cap != 0U ? g_offered_type : 0U};
    bh_broker_request_t copy = {0};
    memcpy(&copy, request, size);
    bh_broker_serve(&header, &copy, &envelope, &g_answer);
    assert(g_answer.status == BHARAT_IPC_STATUS_OK && g_answer.size != 0U);
    return g_answer.response.result;
}
#define ASK(client, operation, ...)                                                         \
    ask(client, BH_DISPLAY_BROKER_V2_OP_##operation, &(__VA_ARGS__), sizeof(__VA_ARGS__))

typedef bharat_display_broker_v2_ProvideDisplayReq_t provide_t;
typedef bharat_display_broker_v2_CreateWindowReq_t window_req_t;
typedef bharat_display_broker_v2_DestroyWindowReq_t unwindow_t;
typedef bharat_display_broker_v2_NextWindowEventsReq_t events_t;
typedef bharat_display_broker_v2_SetTextInputReq_t text_t;
typedef bharat_display_broker_v2_QueryWindowReq_t query_t;
typedef bharat_display_broker_v2_ControlWindowReq_t control_t;
typedef bharat_display_broker_v2_SetDesktopFrontReq_t front_t;
typedef bharat_display_broker_v2_SetThemeReq_t theme_t;
typedef bharat_display_broker_v2_CreateBufferReq_t buffer_t;
typedef bharat_display_broker_v2_PresentRegionReq_t region_t;
typedef bharat_display_broker_v2_QueryDisplayModeReq_t mode_t_;
typedef bharat_display_broker_v2_EnumerateDisplaysReq_t displays_t;

static void check_screen_is_taken_once(void) {
    const provide_t good = {.width = WIDTH, .height = HEIGHT, .stride_bytes = STEP * 4U,
        .pixel_format = BH_DISPLAY_FORMAT_XRGB8888, .length = SCREEN_LENGTH};
    provide_t bad = good;
    assert(ASK(DESKTOP, ENUMERATE_DISPLAYS, (displays_t){0}) == BH_DISPLAY_RESULT_OK);
    assert(g_answer.response.displays.display_count == 0U);
    assert(ASK(INIT, PROVIDE_DISPLAY, good) == BH_DISPLAY_RESULT_INVALID_ARGUMENT); /* no memory */
    g_offered_cap = 9U;
    g_offered_type = BH_IPC_AUTHORITY_TYPE_ENDPOINT;
    assert(ASK(INIT, PROVIDE_DISPLAY, good) == BH_DISPLAY_RESULT_INVALID_ARGUMENT);
    assert(ASK(DESKTOP, CREATE_WINDOW, (window_req_t){.width = 80U, .height = 80U}) ==
           BH_DISPLAY_RESULT_NOT_FOUND && !g_answer.kept_authority);
    bh_broker_tick(); /* nothing to do yet */
    g_offered_type = BH_IPC_AUTHORITY_TYPE_MEMORY;

    g_offered_cap = SCREEN_CAP;
    bad.pixel_format = BH_DISPLAY_FORMAT_RGB565;
    assert(ASK(INIT, PROVIDE_DISPLAY, bad) == BH_DISPLAY_RESULT_FORMAT_UNSUPPORTED);
    bad = good;
    bad.length = STEP * 4U * HEIGHT - 1U;
    assert(ASK(INIT, PROVIDE_DISPLAY, bad) == BH_DISPLAY_RESULT_DESCRIPTOR_INVALID);
    bad = good;
    bad.stride_bytes = WIDTH * 4U - 4U;
    assert(ASK(INIT, PROVIDE_DISPLAY, bad) == BH_DISPLAY_RESULT_DESCRIPTOR_INVALID);
    bad = good;
    bad.width = 0x40000000U; /* times 4 is 0 */
    assert(ASK(INIT, PROVIDE_DISPLAY, bad) == BH_DISPLAY_RESULT_DESCRIPTOR_INVALID);
    g_no_mapping = true;
    assert(ASK(INIT, PROVIDE_DISPLAY, good) == BH_DISPLAY_RESULT_NO_RESOURCES);
    assert(!g_answer.kept_authority);
    g_no_mapping = false;

    assert(ASK(INIT, PROVIDE_DISPLAY, good) == BH_DISPLAY_RESULT_OK && g_answer.kept_authority);
    assert(ASK(OTHER, PROVIDE_DISPLAY, good) == BH_DISPLAY_RESULT_PERMISSION_DENIED);
    assert(!g_answer.kept_authority);
    g_offered_cap = 0U;
}

static void check_display(void) {
    assert(ASK(DESKTOP, ENUMERATE_DISPLAYS, (displays_t){0}) == BH_DISPLAY_RESULT_OK);
    assert(g_answer.response.displays.display_count == 1U);
    const uint64_t display = g_answer.response.displays.display_handle_0;
    assert(ASK(DESKTOP, QUERY_DISPLAY_MODE, (mode_t_){.display_handle = display}) == 0U);
    assert(g_answer.response.mode.width == WIDTH && g_answer.response.mode.height == HEIGHT &&
           g_answer.response.mode.pixel_format == BH_DISPLAY_FORMAT_XRGB8888);
    assert(ASK(DESKTOP, QUERY_DISPLAY_MODE, (mode_t_){.display_handle = display + 1U}) ==
           BH_DISPLAY_RESULT_NOT_FOUND);
}

/* life: the endpoint that tells when the program ends */
static uint32_t ask_window(uint64_t client, window_req_t request, uint32_t life) {
    g_offered_cap = life;
    g_offered_type = BH_IPC_AUTHORITY_TYPE_ENDPOINT;
    const uint32_t result = ASK(client, CREATE_WINDOW, request);
    g_offered_cap = 0U;
    assert(g_answer.kept_authority == (result == BH_DISPLAY_RESULT_OK));
    return result;
}
static uint64_t open_window(uint64_t client, window_req_t request) {
    assert(ask_window(client, request, 1000U + (uint32_t)client) == BH_DISPLAY_RESULT_OK);
    return g_answer.response.create_window.window_handle;
}
static uint64_t open_buffer(uint64_t client, uint64_t window) {
    assert(ASK(client, CREATE_BUFFER, (buffer_t){.lease_handle = window, .length = 100U}) == 0U);
    assert(g_answer.cap_to_send >= 100U);
    return g_answer.response.create_buffer.buffer_handle;
}
static bool nothing_is_open(void) {
    for (uint32_t i = 0; i < BH_WINDOWS_MAX; ++i)
        if (g_has_content[i] || g_has_buffer[i]) return false;
    return true;
}

static void check_window_requests(void) {
    const window_req_t good = {.width = 100U, .height = 80U, .title = "Test"};
    window_req_t bad;
#define REFUSED_WINDOW(field, value, expected)                                             \
    bad = good;                                                                            \
    bad.field = (value);                                                                   \
    assert(ask_window(DESKTOP, bad, 9U) == (expected))
    REFUSED_WINDOW(width, BH_WINDOW_MIN_SIDE - 1U, BH_DISPLAY_RESULT_INVALID_ARGUMENT);
    REFUSED_WINDOW(height, 0U, BH_DISPLAY_RESULT_INVALID_ARGUMENT);
    REFUSED_WINDOW(width, WIDTH + 1U, BH_DISPLAY_RESULT_INVALID_ARGUMENT);
    REFUSED_WINDOW(height, UINT32_MAX, BH_DISPLAY_RESULT_INVALID_ARGUMENT);
    REFUSED_WINDOW(flags, 2U, BH_DISPLAY_RESULT_INVALID_ARGUMENT);
    REFUSED_WINDOW(flags, BH_WINDOW_FLAG_DESKTOP, BH_DISPLAY_RESULT_INVALID_ARGUMENT); /* size */
    REFUSED_WINDOW(reserved, 1U, BH_DISPLAY_RESULT_INVALID_ARGUMENT);
    REFUSED_WINDOW(title[31], 'x', BH_DISPLAY_RESULT_INVALID_ARGUMENT);
    assert(ask_window(DESKTOP, good, 0U) == BH_DISPLAY_RESULT_INVALID_ARGUMENT);
    g_offered_cap = 9U;
    g_offered_type = BH_IPC_AUTHORITY_TYPE_MEMORY;
    assert(ASK(DESKTOP, CREATE_WINDOW, good) == BH_DISPLAY_RESULT_INVALID_ARGUMENT);
    g_no_content = true;
    for (uint32_t i = 0; i < 100U; ++i) /* no failure may use up a place */
        assert(ask_window(DESKTOP, good, 9U) == BH_DISPLAY_RESULT_NO_RESOURCES);
    g_no_content = false;
    assert(nothing_is_open());

    const window_req_t desktop = {.width = WIDTH, .height = HEIGHT, .flags = BH_WINDOW_FLAG_DESKTOP};
    const uint64_t first = open_window(DESKTOP, desktop);
    assert(ask_window(OTHER, desktop, 9U) == BH_DISPLAY_RESULT_BUSY); /* there is one */
    assert(ask_window(DESKTOP, good, 9U) == BH_DISPLAY_RESULT_BUSY);  /* one for each program */
    for (uint64_t client = OTHER; client < OTHER + BH_WINDOWS_MAX - 1U; ++client)
        assert(open_window(client, good) != first);
    assert(ask_window(99U, good, 9U) == BH_DISPLAY_RESULT_NO_RESOURCES);
    assert(ASK(OTHER, DESTROY_WINDOW, (unwindow_t){.window_handle = first}) ==
           BH_DISPLAY_RESULT_NOT_FOUND);
    assert(ASK(DESKTOP, DESTROY_WINDOW, (unwindow_t){.window_handle = first}) == 0U);
    assert(ASK(DESKTOP, DESTROY_WINDOW, (unwindow_t){.window_handle = first}) ==
           BH_DISPLAY_RESULT_NOT_FOUND);
    assert(ASK(0xFFFFU, DESTROY_WINDOW, (unwindow_t){0}) == BH_DISPLAY_RESULT_NOT_FOUND);
    const uint64_t second = open_window(DESKTOP, desktop);
    assert(second != first); /* in the same place, and still another window */
    assert(ASK(DESKTOP, DESTROY_WINDOW, (unwindow_t){.window_handle = first}) ==
           BH_DISPLAY_RESULT_NOT_FOUND);

    /* All programs end at the same time */
    for (uint64_t client = DESKTOP; client < OTHER + BH_WINDOWS_MAX - 1U; ++client) {
        g_ended_cap = 1000U + (uint32_t)client;
        g_now += 1000000000U;
        bh_broker_tick();
    }
    g_ended_cap = 0U;
    assert(nothing_is_open() && g_closed_lives == BH_WINDOWS_MAX + 1U);
}

static void check_regions(uint64_t window, uint64_t buffer) {
    for (uint32_t i = 0; i < sizeof(g_pixels) / 4U; ++i) g_pixels[i] = 0xC0000000U + i;
    region_t region = {.lease_handle = window, .buffer_handle = buffer, .x = 97U, .y = 78U,
                       .width = 3U, .height = 2U, .stride_bytes = 5U * 4U};
    assert(ASK(OTHER, PRESENT_REGION, region) == BH_DISPLAY_RESULT_OK);
    int left = 0, top = 0;
    assert(sscanf(g_log, "DISPLAY_BROKER: WINDOW_SHOWN x=%d y=%d width=100 height=80 title=Test\n",
                  &left, &top) == 2);
    for (int32_t y = 0; y < 80; ++y) {
        for (int32_t x = 0; x < 100; ++x) {
            const bool inside = x >= 97 && y >= 78;
            assert(g_screen[(top + y) * (int32_t)STEP + left + x] ==
                   (inside ? 0xC0000000U + (uint32_t)((y - 78) * 5 + x - 97) : 0U));
        }
    }

    static uint32_t before[STEP * HEIGHT];
    memcpy(before, g_screen, sizeof(before));
    for (uint32_t i = 0; i < sizeof(g_pixels) / 4U; ++i) g_pixels[i] = 0xEEEEEEU;
    const region_t good = region;
#define REFUSED(field, value)                                                            \
    region = good;                                                                       \
    region.field = (value);                                                              \
    assert(ASK(OTHER, PRESENT_REGION, region) == BH_DISPLAY_RESULT_INVALID_ARGUMENT)
    REFUSED(width, 4U);
    REFUSED(width, 0U);
    REFUSED(width, UINT32_MAX);
    REFUSED(height, 3U);
    REFUSED(height, 0U);
    REFUSED(x, 100U);
    REFUSED(x, UINT32_MAX - 1U);
    REFUSED(y, UINT32_MAX);
    REFUSED(stride_bytes, 8U);
    REFUSED(stride_bytes, 21U);
    REFUSED(stride_bytes, 4096U); /* the second row starts behind the buffer */
    REFUSED(stride_bytes, 0xFFFFFFFCU);
    region = good;
    assert(ASK(DESKTOP, PRESENT_REGION, region) == BH_DISPLAY_RESULT_NOT_FOUND);
    region.buffer_handle = window;
    assert(ASK(OTHER, PRESENT_REGION, region) == BH_DISPLAY_RESULT_NOT_FOUND);
    region.buffer_handle = 0U;
    assert(ASK(OTHER, PRESENT_REGION, region) == BH_DISPLAY_RESULT_NOT_FOUND);
    assert(memcmp(before, g_screen, sizeof(before)) == 0);
}

static void check_buffers(void) {
    const uint64_t window =
        open_window(OTHER, (window_req_t){.width = 100U, .height = 80U, .title = "Test"});
    assert(ASK(OTHER, PRESENT_REGION, (region_t){.lease_handle = window, .width = 1U, .height = 1U,
               .stride_bytes = 4U}) == BH_DISPLAY_RESULT_NOT_FOUND); /* before it has a buffer */
    const buffer_t page = {.lease_handle = window, .length = 100U};
    assert(ASK(DESKTOP, CREATE_BUFFER, page) == BH_DISPLAY_RESULT_NOT_FOUND);
    static const uint64_t lengths[] = {0U, BH_MEMORY_MAX_LENGTH + 1ULL, (1ULL << 32) + 100U};
    for (uint32_t i = 0; i < 3U; ++i)
        assert(ASK(OTHER, CREATE_BUFFER, (buffer_t){.lease_handle = window, .length = lengths[i]}) ==
               BH_DISPLAY_RESULT_INVALID_ARGUMENT);
    g_no_memory = true;
    assert(ASK(OTHER, CREATE_BUFFER, page) == BH_DISPLAY_RESULT_NO_RESOURCES &&
           g_answer.cap_to_send == 0U);
    g_no_memory = false;
    const uint64_t buffer = open_buffer(OTHER, window);
    assert(ASK(OTHER, CREATE_BUFFER, page) == BH_DISPLAY_RESULT_BUSY && g_answer.cap_to_send == 0U);

    g_log[0] = '\0';
    check_regions(window, buffer);
    assert(ASK(OTHER, DESTROY_WINDOW, (unwindow_t){.window_handle = window}) == 0U);
    assert(nothing_is_open());
}

static void input(uint16_t type, uint16_t code, int32_t value) {
    if (g_input_first == g_input_count) g_input_first = g_input_count = 0U;
    g_input[g_input_count++] =
        (bh_input_service_event_t){.type = type, .code = code, .value = value};
}

static void check_events(void) {
    assert(!bh_broker_has_windows());
    const uint64_t window = open_window(OTHER, (window_req_t){.width = 100U, .height = 80U});
    const uint64_t buffer = open_buffer(OTHER, window);
    assert(bh_broker_has_windows());
    assert(ASK(OTHER, PRESENT_REGION, (region_t){.lease_handle = window, .buffer_handle = buffer,
               .width = 1U, .height = 1U, .stride_bytes = 4U}) == 0U);
    bh_broker_tell_clients();
    g_told = 0U;
    (void)ASK(OTHER, NEXT_WINDOW_EVENTS, (events_t){.window_handle = window, .max_events = 8U});
    bh_broker_tell_clients();
    assert(g_told == 0U);
    for (uint16_t i = 0; i < 9U; ++i) input(BH_INPUT_EVENT_KEY, 30U, i % 2U == 0U);
    bh_broker_tick();
    bh_broker_tell_clients();
    bh_broker_tell_clients();
    assert(g_told == 1U && g_told_cap == 1000U + OTHER); /* once until it has taken all */
    const events_t ask8 = {.window_handle = window, .max_events = 8U};
    assert(ASK(DESKTOP, NEXT_WINDOW_EVENTS, ask8) == BH_DISPLAY_RESULT_NOT_FOUND);
    assert(g_answer.response.events.event_count == 0U);
    assert(ASK(OTHER, NEXT_WINDOW_EVENTS, (events_t){.window_handle = window, .max_events = 9U}) ==
           BH_DISPLAY_RESULT_INVALID_ARGUMENT);
    assert(ASK(OTHER, SET_TEXT_INPUT, (text_t){.window_handle = window, .wants_text = 2U}) ==
           BH_DISPLAY_RESULT_INVALID_ARGUMENT);
    assert(ASK(DESKTOP, SET_TEXT_INPUT, (text_t){.window_handle = window, .wants_text = 1U}) ==
           BH_DISPLAY_RESULT_NOT_FOUND);
    assert(ASK(OTHER, SET_TEXT_INPUT, (text_t){.window_handle = window, .wants_text = 1U}) == 0U);
    assert(ASK(OTHER, NEXT_WINDOW_EVENTS, (events_t){.window_handle = window}) ==
           BH_DISPLAY_RESULT_INVALID_ARGUMENT);
    assert(ASK(OTHER, NEXT_WINDOW_EVENTS, ask8) == 0U && g_answer.response.events.event_count == 8U);
    bh_broker_tell_clients();
    assert(g_told == 1U);
    assert(ASK(OTHER, NEXT_WINDOW_EVENTS, ask8) == 0U && g_answer.response.events.event_count == 1U);
    assert(ASK(OTHER, NEXT_WINDOW_EVENTS, ask8) == 0U && g_answer.response.events.event_count == 0U);

    /* The user closes the window. The program has time to do it, and then it is gone. */
    int left = 0, top = 0;
    assert(sscanf(g_log, "DISPLAY_BROKER: WINDOW_SHOWN x=%d y=%d", &left, &top) == 2);
    input(BH_INPUT_EVENT_ABSOLUTE, BH_INPUT_AXIS_X, (left + 90) * BH_INPUT_ABSOLUTE_MAX / 199 + 1);
    input(BH_INPUT_EVENT_ABSOLUTE, BH_INPUT_AXIS_Y, (top - 14) * BH_INPUT_ABSOLUTE_MAX / 149 + 1);
    input(BH_INPUT_EVENT_KEY, 0x110U, 1);
    input(BH_INPUT_EVENT_KEY, 0x110U, 0);
    bh_broker_tick();
    bh_broker_tell_clients();
    assert(g_told == 2U);
    assert(ASK(OTHER, NEXT_WINDOW_EVENTS, ask8) == 0U && g_answer.response.events.event_count != 0U);
    assert(g_answer.response.events.events[0].type == BH_WINDOW_EVENT &&
           g_answer.response.events.events[0].code == BH_WINDOW_EVENT_CLOSE);
    g_now += BH_WINDOW_CLOSE_NS - 1U;
    bh_broker_tick();
    assert(ASK(OTHER, NEXT_WINDOW_EVENTS, ask8) == 0U);
    g_now += 1U;
    bh_broker_tick();
    assert(ASK(OTHER, NEXT_WINDOW_EVENTS, ask8) == BH_DISPLAY_RESULT_NOT_FOUND);
    assert(nothing_is_open());
}

static uint64_t show_window(uint64_t client, window_req_t request) {
    const uint64_t window = open_window(client, request);
    assert(ASK(client, PRESENT_REGION, (region_t){.lease_handle = window,
               .buffer_handle = open_buffer(client, window), .width = 1U, .height = 1U,
               .stride_bytes = 4U}) == 0U);
    return window;
}

/* What only the desktop may do */
static void check_desktop_requests(void) {
    const uint64_t desktop = show_window(DESKTOP,
        (window_req_t){.width = WIDTH, .height = HEIGHT, .flags = BH_WINDOW_FLAG_DESKTOP});
    const uint64_t hidden = open_window(OTHER, (window_req_t){.width = 100U, .height = 80U});
    const uint64_t window =
        show_window(OTHER + 1U, (window_req_t){.width = 100U, .height = 80U, .title = "Test"});

    assert(ASK(OTHER + 1U, QUERY_WINDOW, (query_t){.window_handle = window}) ==
           BH_DISPLAY_RESULT_PERMISSION_DENIED);
    assert(ASK(OTHER + 1U, CONTROL_WINDOW, (control_t){.window_handle = window, .target = window,
               .action = BH_WINDOW_ACTION_MINIMIZE}) == BH_DISPLAY_RESULT_PERMISSION_DENIED);
    assert(ASK(OTHER + 1U, SET_DESKTOP_FRONT, (front_t){.window_handle = window}) ==
           BH_DISPLAY_RESULT_PERMISSION_DENIED);
    assert(ASK(OTHER + 1U, SET_THEME, (theme_t){.window_handle = window}) ==
           BH_DISPLAY_RESULT_PERMISSION_DENIED);
    assert(ASK(OTHER + 1U, SET_THEME, (theme_t){.window_handle = desktop}) == BH_DISPLAY_RESULT_NOT_FOUND);

    /* The list has neither the desktop nor a window that shows nothing yet */
    uint32_t found = 0U;
    for (uint32_t place = 0; place < BH_WINDOW_PLACES; ++place) {
        const uint32_t result = ASK(DESKTOP, QUERY_WINDOW, (query_t){.window_handle = desktop, .place = place});
        assert(result == BH_DISPLAY_RESULT_OK || result == BH_DISPLAY_RESULT_NOT_FOUND);
        if (result != BH_DISPLAY_RESULT_OK) continue;
        ++found;
        assert(g_answer.response.query_window.target == window &&
               g_answer.response.query_window.state == BH_WINDOW_STATE_FOCUSED &&
               strcmp(g_answer.response.query_window.title, "Test") == 0);
    }
    assert(found == 1U);
    assert(ASK(DESKTOP, QUERY_WINDOW, (query_t){.window_handle = desktop, .place = BH_WINDOW_PLACES}) ==
           BH_DISPLAY_RESULT_INVALID_ARGUMENT);

    control_t control = {.window_handle = desktop, .target = window, .action = 9U};
    assert(ASK(DESKTOP, CONTROL_WINDOW, control) == BH_DISPLAY_RESULT_INVALID_ARGUMENT);
    control.target = 0U; /* not the first free place */
    control.action = BH_WINDOW_ACTION_CLOSE;
    assert(ASK(DESKTOP, CONTROL_WINDOW, control) == BH_DISPLAY_RESULT_INVALID_ARGUMENT);
    control.target = window + 1U;
    assert(ASK(DESKTOP, CONTROL_WINDOW, control) == BH_DISPLAY_RESULT_NOT_FOUND);
    control.target = hidden;
    control.action = BH_WINDOW_ACTION_ACTIVATE;
    assert(ASK(DESKTOP, CONTROL_WINDOW, control) == BH_DISPLAY_RESULT_OK);
    control.target = window;
    control.action = BH_WINDOW_ACTION_CLOSE;
    assert(ASK(DESKTOP, CONTROL_WINDOW, control) == BH_DISPLAY_RESULT_OK);
    assert(ASK(OTHER + 1U, NEXT_WINDOW_EVENTS, (events_t){.window_handle = window, .max_events = 8U}) == 0U &&
           g_answer.response.events.event_count == 1U &&
           g_answer.response.events.events[0].code == BH_WINDOW_EVENT_CLOSE);

    front_t front = {.window_handle = desktop, .panel_height = HEIGHT / 4U, .menu_x = WIDTH - 1U,
                     .menu_y = HEIGHT - 1U, .menu_width = 1U, .menu_height = 1U};
    assert(ASK(DESKTOP, SET_DESKTOP_FRONT, front) == BH_DISPLAY_RESULT_OK);
    front.menu_width = 2U;
    assert(ASK(DESKTOP, SET_DESKTOP_FRONT, front) == BH_DISPLAY_RESULT_INVALID_ARGUMENT);
    front.menu_width = UINT32_MAX;
    assert(ASK(DESKTOP, SET_DESKTOP_FRONT, front) == BH_DISPLAY_RESULT_INVALID_ARGUMENT);
    front = (front_t){.window_handle = desktop, .panel_height = HEIGHT / 4U + 1U};
    assert(ASK(DESKTOP, SET_DESKTOP_FRONT, front) == BH_DISPLAY_RESULT_INVALID_ARGUMENT);
    front = (front_t){.window_handle = desktop, .menu_y = HEIGHT + 1U};
    assert(ASK(DESKTOP, SET_DESKTOP_FRONT, front) == BH_DISPLAY_RESULT_INVALID_ARGUMENT);
    assert(ASK(DESKTOP, SET_THEME, (theme_t){.window_handle = desktop, .theme = BH_WINDOW_THEME_COUNT}) ==
           BH_DISPLAY_RESULT_INVALID_ARGUMENT);
    assert(ASK(DESKTOP, SET_THEME, (theme_t){.window_handle = desktop}) == BH_DISPLAY_RESULT_OK);

    assert(ASK(OTHER, DESTROY_WINDOW, (unwindow_t){.window_handle = hidden}) == 0U);
    assert(ASK(OTHER + 1U, DESTROY_WINDOW, (unwindow_t){.window_handle = window}) == 0U);
    assert(ASK(DESKTOP, DESTROY_WINDOW, (unwindow_t){.window_handle = desktop}) == 0U);
    assert(nothing_is_open());
}

static bharat_status_t status_of(bharat_ipc_msg_header_t header, uint64_t client) {
    const bh_ipc_receive_envelope_v1_t envelope = {
        .valid_fields = client != 0U ? BH_IPC_ENVELOPE_F_SENDER_PROCESS_OBJECT : 0U,
        .sender_process_object_id = client};
    const bh_broker_request_t request = {0};
    bh_broker_serve(&header, &request, &envelope, &g_answer);
    assert(g_answer.status == BHARAT_IPC_STATUS_OK || g_answer.size == 0U);
    return g_answer.status;
}

static void check_messages(void) {
    const bharat_ipc_msg_header_t good = {.header_version = BHARAT_IPC_HEADER_VERSION_V1,
        .service_id = BH_DISPLAY_BROKER_SERVICE_ID, .interface_version = BH_DISPLAY_BROKER_VERSION,
        .opcode = BH_DISPLAY_BROKER_V2_OP_DESTROY_WINDOW, .payload_size = sizeof(unwindow_t)};
    assert(status_of(good, DESKTOP) == BHARAT_IPC_STATUS_OK);
    assert(status_of(good, 0U) == BHARAT_IPC_STATUS_ERR_PERM);
    bharat_ipc_msg_header_t bad = good;
    bad.interface_version = 1U;
    assert(status_of(bad, DESKTOP) == BHARAT_IPC_STATUS_ERR_VERSION);
    bad = good;
    bad.service_id = 1U;
    assert(status_of(bad, DESKTOP) == BHARAT_IPC_STATUS_ERR_INVALID);
    bad = good;
    bad.payload_size -= 1U;
    assert(status_of(bad, DESKTOP) == BHARAT_IPC_STATUS_ERR_LENGTH);
    bad = good;
    bad.opcode = BH_DISPLAY_BROKER_V2_OP_PRESENT_SURFACE;
    assert(status_of(bad, DESKTOP) == BHARAT_IPC_STATUS_ERR_OPCODE);
    bad.opcode = BH_DISPLAY_BROKER_V2_OP_REQUEST_DISPLAY_LEASE; /* nobody gets the whole screen */
    assert(status_of(bad, DESKTOP) == BHARAT_IPC_STATUS_ERR_OPCODE);
    bad.opcode = 0U;
    assert(status_of(bad, DESKTOP) == BHARAT_IPC_STATUS_ERR_OPCODE);
}

typedef bharat_display_broker_v2_ProvideGpuReq_t gpu_t;
typedef bharat_display_broker_v2_ProvideGpuMemoryReq_t gpu_memory_t;

static uint32_t offer(uint32_t cap, uint32_t opcode, const void *request, uint32_t size) {
    g_offered_cap = cap;
    g_offered_type = BH_IPC_AUTHORITY_TYPE_MEMORY;
    const uint32_t result = ask(INIT, opcode, request, size);
    g_offered_cap = 0U;
    return result;
}
#define OFFER_GPU(cap, what) offer(cap, BH_DISPLAY_BROKER_V2_OP_PROVIDE_GPU, &(what), sizeof(what))
#define OFFER_MEMORY(cap, what)                                                             \
    offer(cap, BH_DISPLAY_BROKER_V2_OP_PROVIDE_GPU_MEMORY, &(what), sizeof(what))

static void check_gpu(void) {
    const gpu_t good = {.registers_length = sizeof(g_gpu.registers), .dma_address = GPU_DMA_ADDRESS,
        .common_offset = GPU_COMMON, .notify_offset = GPU_NOTIFY,
        .notify_multiplier = GPU_NOTIFY_MULTIPLIER, .dma_length = GPU_DMA_LENGTH};
    const gpu_memory_t memory = {0};
    const gpu_memory_t bad_memory = {.reserved_1 = 1U};
    g_has_gpu = true;
    bh_broker_init();
    gpu_reset(WIDTH, HEIGHT);
    assert(OFFER_MEMORY(GPU_MEMORY_CAP, memory) == BH_DISPLAY_RESULT_PERMISSION_DENIED);
    assert(OFFER_GPU(0U, good) == BH_DISPLAY_RESULT_INVALID_ARGUMENT);
    gpu_t bad = good;
    bad.dma_length = BH_VIRTIO_GPU_QUEUE_BYTES;
    assert(OFFER_GPU(REGISTERS_CAP, bad) == BH_DISPLAY_RESULT_DESCRIPTOR_INVALID);
    bad.dma_length = UINT32_MAX;
    assert(OFFER_GPU(REGISTERS_CAP, bad) == BH_DISPLAY_RESULT_DESCRIPTOR_INVALID);
    g_no_mapping = true;
    assert(OFFER_GPU(REGISTERS_CAP, good) == BH_DISPLAY_RESULT_NO_RESOURCES && !g_answer.kept_authority);
    g_no_mapping = false;
    assert(OFFER_GPU(REGISTERS_CAP, good) == BH_DISPLAY_RESULT_OK && g_answer.kept_authority);
    assert(OFFER_GPU(REGISTERS_CAP, good) == BH_DISPLAY_RESULT_PERMISSION_DENIED);
    assert(OFFER_MEMORY(GPU_MEMORY_CAP, bad_memory) == BH_DISPLAY_RESULT_INVALID_ARGUMENT);
    assert(!bh_broker_show());
    assert(OFFER_MEMORY(GPU_MEMORY_CAP, memory) == BH_DISPLAY_RESULT_OK && g_answer.kept_authority);
    assert(OFFER_MEMORY(GPU_MEMORY_CAP, memory) == BH_DISPLAY_RESULT_PERMISSION_DENIED);
    check_display();

    /* Nothing is sent before something is drawn, and what is drawn while the GPU works on the
     * last part follows as soon as it is ready */
    g_gpu.command_count = 0U;
    assert(!bh_broker_show() && g_gpu.command_count == 0U);
    const uint64_t window = open_window(DESKTOP, (window_req_t){.width = WIDTH, .height = HEIGHT,
                                                               .flags = BH_WINDOW_FLAG_DESKTOP});
    const uint64_t buffer = open_buffer(DESKTOP, window);
    g_gpu.stopped = true;
    g_pixels[0] = 0x123456U;
    const region_t region = {.lease_handle = window, .buffer_handle = buffer, .x = 3U, .y = 4U,
                             .width = 1U, .height = 1U, .stride_bytes = 4U};
    assert(ASK(DESKTOP, PRESENT_REGION, region) == BH_DISPLAY_RESULT_OK && !bh_broker_show());
    g_pixels[0] = 0x654321U;
    assert(ASK(DESKTOP, PRESENT_REGION, region) == BH_DISPLAY_RESULT_OK && bh_broker_show());
    g_gpu.stopped = false;
    gpu_work();
    assert(!bh_broker_show());
    gpu_work();
    assert(g_gpu.command_count == 4U && (g_gpu.screen[4U * WIDTH + 3U] & 0xFFFFFFU) == 0x654321U);
    assert(!bh_broker_show() && g_gpu.command_count == 4U);

    /* Programs go on without the screen when the GPU is lost */
    g_gpu.stopped = true;
    assert(ASK(DESKTOP, PRESENT_REGION, region) == BH_DISPLAY_RESULT_OK && !bh_broker_show());
    g_gpu.clock += BH_VIRTIO_GPU_TIMEOUT_NS;
    assert(!bh_broker_show() && strstr(g_log, "GPU_LOST") != NULL);
    assert(ASK(DESKTOP, PRESENT_REGION, region) == BH_DISPLAY_RESULT_OK && !bh_broker_show());

    /* The memory of a GPU that does not start is kept, because the GPU knows its address */
    bh_broker_init();
    gpu_reset(WIDTH, HEIGHT);
    g_gpu.failing = 0x101U;
    assert(OFFER_GPU(REGISTERS_CAP, good) == BH_DISPLAY_RESULT_OK);
    assert(OFFER_MEMORY(GPU_MEMORY_CAP, memory) == BH_DISPLAY_RESULT_NO_RESOURCES);
    assert(g_answer.kept_authority && !bh_broker_show());
}

int main(void) {
    bh_broker_init();
    check_screen_is_taken_once();
    check_display();
    check_window_requests();
    check_buffers();
    check_events();
    check_desktop_requests();
    check_messages();
    check_gpu();
    puts("Display broker tests passed");
    return 0;
}
