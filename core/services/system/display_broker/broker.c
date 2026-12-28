#include "broker.h"
#include "virtio_gpu_queue.h"
#include "windows.h"

#include <bharat/uapi/bootstrap/service_launch.h>
#include <bharat/uapi/display/display_v2.h>
#include <bharat/uapi/system/memory.h>

#define BYTES_PER_PIXEL 4U
#define PAGE_BYTES 4096U
#define MAX_SIDE 16384U
#define DISPLAY_SLOT 1U
#define CHECK_ENDED_NS 250000000ULL

typedef struct {
    uint64_t handle; /* BH_GUI_HANDLE_INVALID: free */
    uint64_t client;
    uint32_t life_cap;
    bool told; /* about events, and it has not taken them all since */
    uint32_t width, height;
    bool desktop;
    uint32_t *content; /* only the broker can see it */
    uint64_t buffer_handle;
    uint32_t buffer_cap;
    uint64_t buffer_length;
    const void *buffer; /* shared with the client */
} window_t;

static struct {
    void *pixels; /* NULL until init provided the screen */
    bharat_display_broker_v2_ProvideDisplayReq_t mode;
    bh_virtio_gpu_place_t gpu_place; /* registers: NULL until init provided a GPU */
    bh_virtio_gpu_t gpu;             /* pixels: NULL if the screen is only memory */
    bool gpu_lost;
    bh_display_handle_t display;
    window_t windows[BH_WINDOWS_MAX];
    uint32_t generation; /* a handle is never used again */
    uint64_t checked_ns;
    bool keyboard_told; /* the log says that the keyboard is on the screen */
} g_broker;

void bh_broker_init(void) { __builtin_memset(&g_broker, 0, sizeof(g_broker)); }

static uint64_t new_handle(uint32_t slot, uint8_t kind) {
    ++g_broker.generation;
    return bh_gui_handle_pack((uint16_t)(slot + 1U), g_broker.generation, kind, BH_GUI_HANDLE_ABI_V1);
}

/* The slot of the window, or -1. Whoever guesses the handle of another client learns no more
 * than that it is not theirs. */
static int32_t window_of(uint64_t client, uint64_t handle) {
    if (handle == BH_GUI_HANDLE_INVALID) return -1;
    for (uint32_t i = 0; i < BH_WINDOWS_MAX; ++i)
        if (g_broker.windows[i].handle == handle && g_broker.windows[i].client == client)
            return (int32_t)i;
    return -1;
}

static void remove_window(uint32_t slot) {
    window_t *window = &g_broker.windows[slot];
    bh_windows_remove(slot);
    bh_broker_content_close(slot);
    if (window->buffer != NULL)
        bh_broker_buffer_close(slot, window->buffer_cap, window->buffer_length);
    bh_broker_close_life(window->life_cap);
    *window = (window_t){0};
}

static bool has_memory(const bh_ipc_receive_envelope_v1_t *envelope) {
    return envelope->authority_cap != 0U &&
           envelope->authority_object_type == BH_IPC_AUTHORITY_TYPE_MEMORY;
}

static void start_screen(void *pixels, const bharat_display_broker_v2_ProvideDisplayReq_t *mode) {
    g_broker.mode = *mode;
    g_broker.pixels = pixels;
    g_broker.display = new_handle(DISPLAY_SLOT - 1U, BH_GUI_RESOURCE_DISPLAY);
    bh_windows_init(pixels, mode->width, mode->height, mode->stride_bytes / BYTES_PER_PIXEL);
    /* The input service answers only the first program that asks, and until init gets its
     * answer there is no other */
    bh_broker_tick();
}

static uint32_t provide_display(const bh_broker_request_t *request,
                                const bh_ipc_receive_envelope_v1_t *envelope,
                                bh_broker_answer_t *answer) {
    const bharat_display_broker_v2_ProvideDisplayReq_t *mode = &request->provide;
    /* init sends it before it starts any program that could ask for a window */
    if (g_broker.pixels != NULL || g_broker.gpu_place.registers != NULL)
        return BH_DISPLAY_RESULT_PERMISSION_DENIED;
    if (!has_memory(envelope)) return BH_DISPLAY_RESULT_INVALID_ARGUMENT;
    if (mode->pixel_format != BH_DISPLAY_FORMAT_XRGB8888 &&
        mode->pixel_format != BH_DISPLAY_FORMAT_ARGB8888)
        return BH_DISPLAY_RESULT_FORMAT_UNSUPPORTED;
    if (mode->width == 0U || mode->width > MAX_SIDE || mode->height == 0U ||
        mode->height > MAX_SIDE || mode->stride_bytes % BYTES_PER_PIXEL != 0U ||
        mode->stride_bytes < mode->width * BYTES_PER_PIXEL ||
        (uint64_t)mode->stride_bytes * mode->height > mode->length)
        return BH_DISPLAY_RESULT_DESCRIPTOR_INVALID;

    void *pixels = NULL;
    if (!bh_broker_map_screen(envelope->authority_cap, mode->length, &pixels))
        return BH_DISPLAY_RESULT_NO_RESOURCES;
    answer->kept_authority = true;
    start_screen(pixels, mode);
    return BH_DISPLAY_RESULT_OK;
}

static uint32_t provide_gpu(const bh_broker_request_t *request,
                            const bh_ipc_receive_envelope_v1_t *envelope,
                            bh_broker_answer_t *answer) {
    const bharat_display_broker_v2_ProvideGpuReq_t *gpu = &request->gpu;
    if (g_broker.pixels != NULL || g_broker.gpu_place.registers != NULL)
        return BH_DISPLAY_RESULT_PERMISSION_DENIED;
    if (!has_memory(envelope)) return BH_DISPLAY_RESULT_INVALID_ARGUMENT;
    if (gpu->registers_length == 0U || gpu->dma_length <= BH_VIRTIO_GPU_QUEUE_BYTES ||
        gpu->dma_length > BH_BOOT_GPU_MEMORY_MAX) return BH_DISPLAY_RESULT_DESCRIPTOR_INVALID;
    void *registers = NULL;
    if (!bh_broker_map_gpu_registers(envelope->authority_cap, gpu->registers_length, &registers))
        return BH_DISPLAY_RESULT_NO_RESOURCES;
    answer->kept_authority = true;
    g_broker.gpu_place = (bh_virtio_gpu_place_t){
        .registers = registers, .registers_length = gpu->registers_length,
        .common_offset = gpu->common_offset, .notify_offset = gpu->notify_offset,
        .notify_multiplier = gpu->notify_multiplier, .dma_address = gpu->dma_address,
        .dma_length = gpu->dma_length};
    return BH_DISPLAY_RESULT_OK;
}

static uint32_t provide_gpu_memory(const bh_broker_request_t *request,
                                   const bh_ipc_receive_envelope_v1_t *envelope,
                                   bh_broker_answer_t *answer) {
    bh_virtio_gpu_place_t *place = &g_broker.gpu_place;
    if (place->registers == NULL || place->dma != NULL) return BH_DISPLAY_RESULT_PERMISSION_DENIED;
    if (!has_memory(envelope) || request->gpu_memory.reserved_0 != 0U ||
        request->gpu_memory.reserved_1 != 0U) return BH_DISPLAY_RESULT_INVALID_ARGUMENT;
    if (!bh_broker_map_screen(envelope->authority_cap, place->dma_length, &place->dma))
        return BH_DISPLAY_RESULT_NO_RESOURCES;
    /* Also if the GPU does not start: it knows the address of the memory from now on */
    answer->kept_authority = true;
    if (!bh_virtio_gpu_open(&g_broker.gpu, place, bh_broker_now_ns)) {
        g_broker.gpu.pixels = NULL;
        bh_broker_log("DISPLAY_BROKER: GPU_NOT_USABLE\n");
        return BH_DISPLAY_RESULT_NO_RESOURCES;
    }
    bh_broker_log("DISPLAY_BROKER: GPU_READY\n");
    const bharat_display_broker_v2_ProvideDisplayReq_t mode = {
        .width = g_broker.gpu.width, .height = g_broker.gpu.height,
        .stride_bytes = g_broker.gpu.width * BYTES_PER_PIXEL,
        .pixel_format = BH_DISPLAY_FORMAT_XRGB8888};
    start_screen(g_broker.gpu.pixels, &mode);
    return BH_DISPLAY_RESULT_OK;
}

bool bh_broker_show(void) {
    bh_virtio_gpu_t *gpu = &g_broker.gpu;
    if (gpu->pixels == NULL || g_broker.gpu_lost) return false;
    if (!bh_virtio_gpu_is_ready(gpu)) {
        if (!gpu->broken) return true;
        g_broker.gpu_lost = true;
        bh_broker_log("DISPLAY_BROKER: GPU_LOST\n");
        return false;
    }
    bh_rect_t part;
    if (bh_windows_take_changed(&part))
        bh_virtio_gpu_show(gpu, (uint32_t)part.left, (uint32_t)part.top,
                           (uint32_t)(part.right - part.left), (uint32_t)(part.bottom - part.top));
    return false;
}

static uint32_t query_mode(const bh_broker_request_t *request, bh_broker_answer_t *answer) {
    if (g_broker.pixels == NULL || request->mode.display_handle != g_broker.display)
        return BH_DISPLAY_RESULT_NOT_FOUND;
    answer->response.mode.width = g_broker.mode.width;
    answer->response.mode.height = g_broker.mode.height;
    answer->response.mode.pixel_format = BH_DISPLAY_FORMAT_XRGB8888;
    return BH_DISPLAY_RESULT_OK; /* refresh_hz stays 0: nothing here knows it */
}

static bool has_desktop(void) {
    for (uint32_t i = 0; i < BH_WINDOWS_MAX; ++i)
        if (g_broker.windows[i].desktop) return true;
    return false;
}

static uint32_t create_window(const bh_broker_request_t *request, uint64_t client,
                              const bh_ipc_receive_envelope_v1_t *envelope,
                              bh_broker_answer_t *answer) {
    const bharat_display_broker_v2_CreateWindowReq_t *wanted = &request->create_window;
    if (g_broker.pixels == NULL) return BH_DISPLAY_RESULT_NOT_FOUND;
    const bool desktop = (wanted->flags & BH_WINDOW_FLAG_DESKTOP) != 0U;
    if ((wanted->flags & ~BH_WINDOW_FLAG_DESKTOP) != 0U || wanted->reserved != 0U ||
        envelope->authority_cap == 0U ||
        envelope->authority_object_type != BH_IPC_AUTHORITY_TYPE_ENDPOINT ||
        wanted->title[sizeof(wanted->title) - 1U] != '\0') return BH_DISPLAY_RESULT_INVALID_ARGUMENT;
    if (wanted->width > g_broker.mode.width || wanted->height > g_broker.mode.height ||
        (uint64_t)wanted->width * wanted->height * BYTES_PER_PIXEL > BH_BROKER_CONTENT_MAX)
        return BH_DISPLAY_RESULT_INVALID_ARGUMENT;
    if (desktop ? wanted->width != g_broker.mode.width || wanted->height != g_broker.mode.height
                : wanted->width < BH_WINDOW_MIN_SIDE || wanted->height < BH_WINDOW_MIN_SIDE)
        return BH_DISPLAY_RESULT_INVALID_ARGUMENT;
    if (desktop && has_desktop()) return BH_DISPLAY_RESULT_BUSY;
    /* One window for each program, so that none can use up the places of all others */
    for (uint32_t i = 0; i < BH_WINDOWS_MAX; ++i)
        if (g_broker.windows[i].client == client) return BH_DISPLAY_RESULT_BUSY;

    const int32_t slot = bh_windows_free_slot();
    if (slot < 0) return BH_DISPLAY_RESULT_NO_RESOURCES;
    uint32_t *content = bh_broker_content_open(
        (uint32_t)slot, (uint64_t)wanted->width * wanted->height * BYTES_PER_PIXEL);
    if (content == NULL) return BH_DISPLAY_RESULT_NO_RESOURCES;
    answer->kept_authority = true;
    window_t *window = &g_broker.windows[slot];
    *window = (window_t){.handle = new_handle((uint32_t)slot, BH_GUI_RESOURCE_SURFACE),
                         .client = client, .life_cap = envelope->authority_cap,
                         .width = wanted->width, .height = wanted->height, .desktop = desktop,
                         .content = content};
    const bh_window_shape_t shape = {.width = wanted->width, .height = wanted->height,
                                     .desktop = desktop, .title = wanted->title};
    bh_windows_add((uint32_t)slot, &shape, content);
    answer->response.create_window.window_handle = window->handle;
    return BH_DISPLAY_RESULT_OK;
}

static uint32_t create_buffer(const bh_broker_request_t *request, uint32_t slot,
                              bh_broker_answer_t *answer) {
    window_t *window = &g_broker.windows[slot];
    if (request->create_buffer.length == 0U || request->create_buffer.length > BH_MEMORY_MAX_LENGTH)
        return BH_DISPLAY_RESULT_INVALID_ARGUMENT;
    if (window->buffer != NULL) return BH_DISPLAY_RESULT_BUSY;
    const uint64_t length =
        (request->create_buffer.length + PAGE_BYTES - 1U) & ~(uint64_t)(PAGE_BYTES - 1U);
    if (!bh_broker_buffer_open(slot, length, &window->buffer_cap, &window->buffer))
        return BH_DISPLAY_RESULT_NO_RESOURCES;
    window->buffer_length = length;
    window->buffer_handle = new_handle(slot, BH_GUI_RESOURCE_BUFFER);
    answer->response.create_buffer.buffer_handle = window->buffer_handle;
    answer->cap_to_send = window->buffer_cap;
    return BH_DISPLAY_RESULT_OK;
}

static char *add_text(char *end, const char *text) {
    while (*text != '\0') *end++ = *text++;
    return end;
}

static char *add_number(char *end, uint32_t value) {
    char digits[10];
    uint32_t count = 0;
    do digits[count++] = (char)('0' + value % 10U); while ((value /= 10U) != 0U);
    while (count != 0U) *end++ = digits[--count];
    return end;
}

/* So that a test knows where to click. A new window is always inside the screen. */
static void log_shown(uint32_t slot) {
    const bh_rect_t at = bh_windows_place(slot);
    char line[128];
    char *end = add_number(add_text(line, "DISPLAY_BROKER: WINDOW_SHOWN x="), (uint32_t)at.left);
    end = add_number(add_text(end, " y="), (uint32_t)at.top);
    end = add_number(add_text(end, " width="), (uint32_t)(at.right - at.left));
    end = add_number(add_text(end, " height="), (uint32_t)(at.bottom - at.top));
    end = add_text(add_text(end, " title="), bh_windows_title(slot));
    *add_text(end, "\n") = '\0';
    bh_broker_log(line);
}

static uint32_t present_region(const bh_broker_request_t *request, uint32_t slot) {
    const bharat_display_broker_v2_PresentRegionReq_t *region = &request->present;
    const window_t *window = &g_broker.windows[slot];
    if (window->buffer == NULL || region->buffer_handle != window->buffer_handle)
        return BH_DISPLAY_RESULT_NOT_FOUND;
    if (region->width == 0U || region->height == 0U || region->x >= window->width ||
        region->y >= window->height || region->width > window->width - region->x ||
        region->height > window->height - region->y ||
        region->stride_bytes % BYTES_PER_PIXEL != 0U ||
        region->stride_bytes < region->width * BYTES_PER_PIXEL ||
        (uint64_t)region->stride_bytes * (region->height - 1U) +
                (uint64_t)region->width * BYTES_PER_PIXEL > window->buffer_length)
        return BH_DISPLAY_RESULT_INVALID_ARGUMENT;

    const uint32_t from_step = region->stride_bytes / BYTES_PER_PIXEL;
    for (uint32_t row = 0; row < region->height; ++row) {
        /* The client can write to its buffer at any time, but only spoils its own window */
        const volatile uint32_t *from =
            (const volatile uint32_t *)window->buffer + (uint64_t)row * from_step;
        uint32_t *to = window->content + (uint64_t)(region->y + row) * window->width + region->x;
        for (uint32_t i = 0; i < region->width; ++i) to[i] = from[i];
    }
    const bh_rect_t part = {(int32_t)region->x, (int32_t)region->y,
                            (int32_t)(region->x + region->width),
                            (int32_t)(region->y + region->height)};
    const bool is_new = !bh_windows_is_visible(slot);
    bh_windows_update(slot, &part);
    if (is_new && !window->desktop) log_shown(slot);
    return BH_DISPLAY_RESULT_OK;
}

static uint32_t next_events(const bh_broker_request_t *request, uint32_t slot,
                            bh_broker_answer_t *answer) {
    bharat_display_broker_v2_NextWindowEventsResp_t *events = &answer->response.events;
    const uint32_t max = request->events.max_events;
    if (request->events.reserved != 0U || max == 0U ||
        max > sizeof(events->events) / sizeof(events->events[0])) return BH_DISPLAY_RESULT_INVALID_ARGUMENT;
    events->event_count = bh_windows_take(slot, events->events, max);
    if (events->event_count < max) g_broker.windows[slot].told = false;
    return BH_DISPLAY_RESULT_OK;
}

static uint32_t set_text_input(const bh_broker_request_t *request, uint32_t slot) {
    if (request->text_input.wants_text > 1U || request->text_input.reserved != 0U)
        return BH_DISPLAY_RESULT_INVALID_ARGUMENT;
    bh_windows_set_wants_text(slot, request->text_input.wants_text == 1U);
    return BH_DISPLAY_RESULT_OK;
}

/* ---- for the desktop only ---- */

static uint32_t query_window(const bh_broker_request_t *request, bh_broker_answer_t *answer) {
    const uint32_t place = request->query_window.place;
    if (place >= BH_WINDOWS_MAX || request->query_window.reserved != 0U)
        return BH_DISPLAY_RESULT_INVALID_ARGUMENT;
    if (g_broker.windows[place].handle == BH_GUI_HANDLE_INVALID || g_broker.windows[place].desktop ||
        !bh_windows_is_visible(place)) return BH_DISPLAY_RESULT_NOT_FOUND;
    bharat_display_broker_v2_QueryWindowResp_t *window = &answer->response.query_window;
    window->state = bh_windows_state(place);
    window->target = g_broker.windows[place].handle;
    (void)add_text(window->title, bh_windows_title(place));
    return BH_DISPLAY_RESULT_OK;
}

static uint32_t control_window(const bh_broker_request_t *request) {
    const bharat_display_broker_v2_ControlWindowReq_t *control = &request->control;
    if (control->reserved != 0U || control->target == BH_GUI_HANDLE_INVALID)
        return BH_DISPLAY_RESULT_INVALID_ARGUMENT;
    uint32_t slot = 0;
    while (slot < BH_WINDOWS_MAX && g_broker.windows[slot].handle != control->target) ++slot;
    if (slot == BH_WINDOWS_MAX) return BH_DISPLAY_RESULT_NOT_FOUND; /* it has just closed */
    switch (control->action) {
    case BH_WINDOW_ACTION_ACTIVATE: bh_windows_activate(slot); break;
    case BH_WINDOW_ACTION_MINIMIZE: bh_windows_minimize(slot); break;
    case BH_WINDOW_ACTION_CLOSE: bh_windows_close(slot, bh_broker_now_ns()); break;
    default: return BH_DISPLAY_RESULT_INVALID_ARGUMENT;
    }
    return BH_DISPLAY_RESULT_OK;
}

static uint32_t set_desktop_front(const bh_broker_request_t *request) {
    const bharat_display_broker_v2_SetDesktopFrontReq_t *front = &request->front;
    const uint32_t width = g_broker.mode.width, height = g_broker.mode.height;
    /* Some room for the windows must stay */
    if (front->reserved != 0U || front->panel_height > height / 4U || front->menu_x > width ||
        front->menu_y > height || front->menu_width > width - front->menu_x ||
        front->menu_height > height - front->menu_y) return BH_DISPLAY_RESULT_INVALID_ARGUMENT;
    const bh_rect_t menu = {(int32_t)front->menu_x, (int32_t)front->menu_y,
                            (int32_t)(front->menu_x + front->menu_width),
                            (int32_t)(front->menu_y + front->menu_height)};
    bh_windows_set_front((int32_t)front->panel_height, &menu);
    return BH_DISPLAY_RESULT_OK;
}

static uint32_t set_theme(const bh_broker_request_t *request) {
    if (request->theme.theme >= BH_WINDOW_THEME_COUNT || request->theme.reserved != 0U)
        return BH_DISPLAY_RESULT_INVALID_ARGUMENT;
    bh_windows_set_theme(request->theme.theme);
    return BH_DISPLAY_RESULT_OK;
}

static uint32_t serve_desktop(uint32_t opcode, const bh_broker_request_t *request, uint32_t slot,
                              bh_broker_answer_t *answer) {
    if (!g_broker.windows[slot].desktop) return BH_DISPLAY_RESULT_PERMISSION_DENIED;
    switch (opcode) {
    case BH_DISPLAY_BROKER_V2_OP_QUERY_WINDOW: return query_window(request, answer);
    case BH_DISPLAY_BROKER_V2_OP_CONTROL_WINDOW: return control_window(request);
    case BH_DISPLAY_BROKER_V2_OP_SET_DESKTOP_FRONT: return set_desktop_front(request);
    default: return set_theme(request);
    }
}

static uint32_t serve_window(uint32_t opcode, const bh_broker_request_t *request, uint64_t client,
                             bh_broker_answer_t *answer) {
    /* The window is the first field of each of these requests */
    const int32_t slot = window_of(client, request->destroy_window.window_handle);
    if (slot < 0) return BH_DISPLAY_RESULT_NOT_FOUND;
    switch (opcode) {
    case BH_DISPLAY_BROKER_V2_OP_CREATE_BUFFER: return create_buffer(request, (uint32_t)slot, answer);
    case BH_DISPLAY_BROKER_V2_OP_PRESENT_REGION: return present_region(request, (uint32_t)slot);
    case BH_DISPLAY_BROKER_V2_OP_NEXT_WINDOW_EVENTS: return next_events(request, (uint32_t)slot, answer);
    case BH_DISPLAY_BROKER_V2_OP_SET_TEXT_INPUT: return set_text_input(request, (uint32_t)slot);
    case BH_DISPLAY_BROKER_V2_OP_DESTROY_WINDOW:
        remove_window((uint32_t)slot);
        return BH_DISPLAY_RESULT_OK;
    default: return serve_desktop(opcode, request, (uint32_t)slot, answer);
    }
}

/* false: not an operation of this service */
static bool sizes_of(uint32_t opcode, uint32_t *request, uint32_t *response) {
#define SIZES(name)                                                                     \
    *request = sizeof(bharat_display_broker_v2_##name##Req_t);                          \
    *response = sizeof(bharat_display_broker_v2_##name##Resp_t);                        \
    return true
    switch (opcode) {
    case BH_DISPLAY_BROKER_V2_OP_ENUMERATE_DISPLAYS: SIZES(EnumerateDisplays);
    case BH_DISPLAY_BROKER_V2_OP_QUERY_DISPLAY_MODE: SIZES(QueryDisplayMode);
    case BH_DISPLAY_BROKER_V2_OP_CREATE_BUFFER: SIZES(CreateBuffer);
    case BH_DISPLAY_BROKER_V2_OP_PRESENT_REGION: SIZES(PresentRegion);
    case BH_DISPLAY_BROKER_V2_OP_PROVIDE_DISPLAY: SIZES(ProvideDisplay);
    case BH_DISPLAY_BROKER_V2_OP_CREATE_WINDOW: SIZES(CreateWindow);
    case BH_DISPLAY_BROKER_V2_OP_DESTROY_WINDOW: SIZES(DestroyWindow);
    case BH_DISPLAY_BROKER_V2_OP_NEXT_WINDOW_EVENTS: SIZES(NextWindowEvents);
    case BH_DISPLAY_BROKER_V2_OP_SET_TEXT_INPUT: SIZES(SetTextInput);
    case BH_DISPLAY_BROKER_V2_OP_QUERY_WINDOW: SIZES(QueryWindow);
    case BH_DISPLAY_BROKER_V2_OP_CONTROL_WINDOW: SIZES(ControlWindow);
    case BH_DISPLAY_BROKER_V2_OP_SET_DESKTOP_FRONT: SIZES(SetDesktopFront);
    case BH_DISPLAY_BROKER_V2_OP_SET_THEME: SIZES(SetTheme);
    case BH_DISPLAY_BROKER_V2_OP_PROVIDE_GPU: SIZES(ProvideGpu);
    case BH_DISPLAY_BROKER_V2_OP_PROVIDE_GPU_MEMORY: SIZES(ProvideGpuMemory);
    default: return false;
    }
#undef SIZES
}

static bharat_status_t check_request(const bharat_ipc_msg_header_t *header,
                                     const bh_ipc_receive_envelope_v1_t *envelope,
                                     uint32_t *response_size) {
    uint32_t expected = 0U;
    if (header->header_version != BHARAT_IPC_HEADER_VERSION_V1 ||
        header->interface_version != BH_DISPLAY_BROKER_VERSION) return BHARAT_IPC_STATUS_ERR_VERSION;
    if (header->service_id != BH_DISPLAY_BROKER_SERVICE_ID) return BHARAT_IPC_STATUS_ERR_INVALID;
    if (!sizes_of(header->opcode, &expected, response_size)) return BHARAT_IPC_STATUS_ERR_OPCODE;
    if (header->payload_size != expected) return BHARAT_IPC_STATUS_ERR_LENGTH;
    if ((envelope->valid_fields & BH_IPC_ENVELOPE_F_SENDER_PROCESS_OBJECT) == 0U ||
        envelope->sender_process_object_id == 0U) return BHARAT_IPC_STATUS_ERR_PERM;
    return BHARAT_IPC_STATUS_OK;
}

void bh_broker_serve(const bharat_ipc_msg_header_t *header, const bh_broker_request_t *request,
                     const bh_ipc_receive_envelope_v1_t *envelope, bh_broker_answer_t *answer) {
    *answer = (bh_broker_answer_t){0};
    uint32_t size = 0U;
    answer->status = check_request(header, envelope, &size);
    if (answer->status != BHARAT_IPC_STATUS_OK) return;
    answer->size = size;

    const uint64_t client = envelope->sender_process_object_id;
    uint32_t result;
    switch (header->opcode) {
    case BH_DISPLAY_BROKER_V2_OP_ENUMERATE_DISPLAYS:
        answer->response.displays.display_count = g_broker.pixels != NULL ? 1U : 0U;
        answer->response.displays.display_handle_0 = g_broker.display;
        result = BH_DISPLAY_RESULT_OK;
        break;
    case BH_DISPLAY_BROKER_V2_OP_QUERY_DISPLAY_MODE: result = query_mode(request, answer); break;
    case BH_DISPLAY_BROKER_V2_OP_PROVIDE_DISPLAY:
        result = provide_display(request, envelope, answer);
        break;
    case BH_DISPLAY_BROKER_V2_OP_PROVIDE_GPU: result = provide_gpu(request, envelope, answer); break;
    case BH_DISPLAY_BROKER_V2_OP_PROVIDE_GPU_MEMORY:
        result = provide_gpu_memory(request, envelope, answer);
        break;
    case BH_DISPLAY_BROKER_V2_OP_CREATE_WINDOW:
        result = create_window(request, client, envelope, answer);
        break;
    default: result = serve_window(header->opcode, request, client, answer); break;
    }
    answer->response.result = result;
}

/* For a test, as in log_shown() */
static void log_keyboard(void) {
    const bool visible = bh_windows_keyboard_top() < (int32_t)g_broker.mode.height;
    if (visible == g_broker.keyboard_told) return;
    g_broker.keyboard_told = visible;
    char line[64];
    char *end = add_text(line, visible ? "DISPLAY_BROKER: KEYBOARD_SHOWN y=" : "DISPLAY_BROKER: KEYBOARD_HIDDEN");
    if (visible) end = add_number(end, (uint32_t)bh_windows_keyboard_top());
    *add_text(end, "\n") = '\0';
    bh_broker_log(line);
}

bool bh_broker_has_windows(void) {
    for (uint32_t i = 0; i < BH_WINDOWS_MAX; ++i)
        if (g_broker.windows[i].handle != BH_GUI_HANDLE_INVALID) return true;
    return false;
}

void bh_broker_tell_clients(void) {
    for (uint32_t i = 0; i < BH_WINDOWS_MAX; ++i) {
        window_t *window = &g_broker.windows[i];
        if (window->handle == BH_GUI_HANDLE_INVALID || window->told || !bh_windows_has_events(i))
            continue;
        window->told = true;
        bh_broker_tell_client(window->life_cap);
    }
}

void bh_broker_tick(void) {
    if (g_broker.pixels == NULL) return;
    const uint64_t now = bh_broker_now_ns();
    bh_input_service_event_t events[BH_INPUT_SERVICE_MAX_EVENTS];
    /* A few answers at most, because the programs wait for theirs meanwhile */
    for (uint32_t round = 0; round < 4U; ++round) {
        const uint32_t count = bh_broker_read_input(events);
        for (uint32_t i = 0; i < count; ++i) bh_windows_input(&events[i], now);
        if (count < BH_INPUT_SERVICE_MAX_EVENTS) break;
    }
    log_keyboard();
    const bool check_ended = now - g_broker.checked_ns >= CHECK_ENDED_NS;
    if (check_ended) g_broker.checked_ns = now;
    for (uint32_t i = 0; i < BH_WINDOWS_MAX; ++i) {
        if (g_broker.windows[i].handle == BH_GUI_HANDLE_INVALID) continue;
        if (check_ended && bh_broker_client_has_ended(g_broker.windows[i].life_cap)) {
            remove_window(i);
            bh_broker_log("DISPLAY_BROKER: WINDOW_OF_ENDED_PROGRAM_REMOVED\n");
        } else if (bh_windows_close_overdue(i, now)) {
            remove_window(i);
            bh_broker_log("DISPLAY_BROKER: WINDOW_CLOSED_WITHOUT_ITS_PROGRAM\n");
        }
    }
}
