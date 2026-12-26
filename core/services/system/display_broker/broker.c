#include "broker.h"

#include <bharat/uapi/display/display_v2.h>
#include <bharat/uapi/display/lease.h>
#include <bharat/uapi/system/memory.h>

#include "../../../stacks/media/compositor/compositor_core.h"

#define BYTES_PER_PIXEL 4U
#define PAGE_BYTES 4096U
#define MAX_SIDE 16384U

typedef struct {
    bh_gui_buffer_handle_t handle; /* BH_GUI_HANDLE_INVALID: free */
    uint32_t cap;
    uint64_t length;
    const void *pixels;
} shared_buffer_t;

static struct {
    void *pixels; /* NULL until init provided the screen */
    bharat_display_broker_v2_ProvideDisplayReq_t mode;
    bh_display_handle_t display;
} g_screen;

static bh_compositor_core_t g_core;
static shared_buffer_t g_buffers[MAX_BUFFERS]; /* the same slots as g_core.buffers */

void bh_broker_init(void) {
    const bh_profile_caps_t caps = {.profile_class = BH_PROFILE_CLASS_DESKTOP, .ui_enabled = true};
    bh_compositor_core_init(&g_core, &caps, NULL);
    for (uint32_t i = 0; i < MAX_BUFFERS; ++i) g_buffers[i] = (shared_buffer_t){0};
    g_screen.pixels = NULL;
    g_screen.display = BH_GUI_HANDLE_INVALID;
}

/* The lease, if it is active and belongs to the client. Whoever guesses the handle of
 * another client learns no more than that it is not theirs. */
static const bh_lease_entry_t *lease_of(uint64_t client, bh_display_lease_handle_t handle) {
    if (!bh_gui_handle_validate(handle, BH_GUI_RESOURCE_LEASE)) return NULL;
    const uint32_t index = (uint32_t)bh_gui_handle_get_slot(handle) - 1U;
    if (index >= MAX_LEASES) return NULL;
    const bh_lease_entry_t *lease = &g_core.leases[index];
    return lease->active && lease->handle == handle && lease->client_object_id == client &&
                   lease->state == BHARAT_DISPLAY_LEASE_STATE_ACTIVE ? lease : NULL;
}

/* Ends the memory of every buffer that the core gave up, also with its lease */
static void close_released_buffers(void) {
    for (uint32_t i = 0; i < MAX_BUFFERS; ++i) {
        shared_buffer_t *buffer = &g_buffers[i];
        if (buffer->handle == BH_GUI_HANDLE_INVALID ||
            (g_core.buffers[i].active && g_core.buffers[i].handle == buffer->handle)) continue;
        bh_broker_memory_close(buffer->cap);
        *buffer = (shared_buffer_t){0};
    }
}

static uint32_t provide_display(const bh_broker_request_t *request,
                                const bh_ipc_receive_envelope_v1_t *envelope,
                                bh_broker_answer_t *answer) {
    const bharat_display_broker_v2_ProvideDisplayReq_t *mode = &request->provide;
    /* init sends it before it starts any program that could ask for a screen */
    if (g_screen.pixels != NULL) return BH_DISPLAY_RESULT_PERMISSION_DENIED;
    if (envelope->authority_cap == 0U ||
        envelope->authority_object_type != BH_IPC_AUTHORITY_TYPE_MEMORY)
        return BH_DISPLAY_RESULT_INVALID_ARGUMENT;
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
    /* Clients draw XRGB8888, and a screen with alpha ignores the difference */
    const bh_display_result_t result = bh_compositor_add_display(
        &g_core, mode->width, mode->height, 0U, BH_DISPLAY_FORMAT_XRGB8888, &g_screen.display);
    if (result != BH_DISPLAY_RESULT_OK) return result;
    g_screen.mode = *mode;
    g_screen.pixels = pixels;
    return BH_DISPLAY_RESULT_OK;
}

static uint32_t query_mode(const bh_broker_request_t *request, bh_broker_answer_t *answer) {
    if (g_screen.pixels == NULL || request->mode.display_handle != g_screen.display)
        return BH_DISPLAY_RESULT_NOT_FOUND;
    answer->response.mode.width = g_screen.mode.width;
    answer->response.mode.height = g_screen.mode.height;
    answer->response.mode.pixel_format = BH_DISPLAY_FORMAT_XRGB8888;
    return BH_DISPLAY_RESULT_OK; /* refresh_hz stays 0: nothing here knows it */
}

static uint32_t request_lease(const bh_broker_request_t *request, uint64_t client,
                              bh_broker_answer_t *answer) {
    const uint32_t known = BHARAT_DISPLAY_RIGHT_LEASE | BHARAT_DISPLAY_RIGHT_WRITE |
                           BHARAT_DISPLAY_RIGHT_PRESENT;
    const uint32_t rights = request->request_lease.requested_rights;
    if (g_screen.pixels == NULL || request->request_lease.display_handle != g_screen.display)
        return BH_DISPLAY_RESULT_NOT_FOUND;
    if ((rights & ~known) != 0U) return BH_DISPLAY_RESULT_PERMISSION_DENIED;
    /* No program can take the screen away from the one that has it */
    if (g_core.displays[bh_gui_handle_get_slot(g_screen.display) - 1U].active_lease !=
        BH_GUI_HANDLE_INVALID) return BH_DISPLAY_RESULT_BUSY;
    bh_display_lease_handle_t lease = BH_GUI_HANDLE_INVALID;
    const bh_display_result_t result =
        bh_compositor_request_lease(&g_core, g_screen.display, rights, 0U, client, &lease);
    if (result == BH_DISPLAY_RESULT_OK) {
        answer->response.request_lease.granted_rights = rights;
        answer->response.request_lease.lease_handle = lease;
    }
    return result;
}

static uint32_t create_buffer(const bh_broker_request_t *request, const bh_lease_entry_t *lease,
                              bh_broker_answer_t *answer) {
    if ((lease->rights & BHARAT_DISPLAY_RIGHT_WRITE) == 0U)
        return BH_DISPLAY_RESULT_PERMISSION_DENIED;
    if (request->create_buffer.length == 0U || request->create_buffer.length > BH_MEMORY_MAX_LENGTH)
        return BH_DISPLAY_RESULT_INVALID_ARGUMENT;
    const uint32_t length =
        ((uint32_t)request->create_buffer.length + PAGE_BYTES - 1U) & ~(PAGE_BYTES - 1U);
    /* To the core it is one row of pixels, since every presentation has its own shape */
    const bh_display_buffer_desc_t desc = {
        .abi_version = BH_GUI_HANDLE_ABI_V1, .struct_size = sizeof(desc),
        .width = length / BYTES_PER_PIXEL, .height = 1U,
        .pixel_format = BH_DISPLAY_FORMAT_XRGB8888,
        .usage_flags = BH_DISPLAY_BUFFER_USAGE_CPU_WRITE,
        .memory_domain = BH_DISPLAY_MEMORY_DOMAIN_SYSTEM, .plane_count = 1U,
        .total_size_bytes = length, .modifier = BH_DISPLAY_MODIFIER_LINEAR,
        .planes = {{.size_bytes = length, .stride_bytes = length}}};
    bh_gui_buffer_handle_t handle = BH_GUI_HANDLE_INVALID;
    const bh_display_result_t result =
        bh_compositor_register_buffer(&g_core, lease->handle, &desc, &handle);
    if (result != BH_DISPLAY_RESULT_OK) return result;

    const uint32_t slot = (uint32_t)bh_gui_handle_get_slot(handle) - 1U;
    shared_buffer_t *buffer = &g_buffers[slot];
    if (!bh_broker_memory_open(slot, length, &buffer->cap, &buffer->pixels)) {
        (void)bh_compositor_release_buffer(&g_core, lease->handle, handle);
        return BH_DISPLAY_RESULT_NO_RESOURCES;
    }
    buffer->handle = handle;
    buffer->length = length;
    answer->response.create_buffer.buffer_handle = handle;
    answer->cap_to_send = buffer->cap;
    return BH_DISPLAY_RESULT_OK;
}

static void copy_row(volatile uint32_t *to, const volatile uint32_t *from, uint32_t pixels) {
    for (uint32_t i = 0; i < pixels; ++i) to[i] = from[i];
}

static uint32_t present_region(const bh_broker_request_t *request, const bh_lease_entry_t *lease) {
    const bharat_display_broker_v2_PresentRegionReq_t *region = &request->present;
    if ((lease->rights & BHARAT_DISPLAY_RIGHT_PRESENT) == 0U)
        return BH_DISPLAY_RESULT_PERMISSION_DENIED;
    if (!bh_gui_handle_validate(region->buffer_handle, BH_GUI_RESOURCE_BUFFER))
        return BH_DISPLAY_RESULT_INVALID_ARGUMENT;
    const uint32_t slot = (uint32_t)bh_gui_handle_get_slot(region->buffer_handle) - 1U;
    if (slot >= MAX_BUFFERS || g_buffers[slot].handle != region->buffer_handle ||
        g_core.buffers[slot].lease_handle != lease->handle) return BH_DISPLAY_RESULT_NOT_FOUND;

    if (region->width == 0U || region->height == 0U || region->x >= g_screen.mode.width ||
        region->y >= g_screen.mode.height || region->width > g_screen.mode.width - region->x ||
        region->height > g_screen.mode.height - region->y ||
        region->stride_bytes % BYTES_PER_PIXEL != 0U ||
        region->stride_bytes < region->width * BYTES_PER_PIXEL ||
        (uint64_t)region->stride_bytes * (region->height - 1U) +
                (uint64_t)region->width * BYTES_PER_PIXEL > g_buffers[slot].length)
        return BH_DISPLAY_RESULT_INVALID_ARGUMENT;

    const uint32_t *from = g_buffers[slot].pixels;
    const uint32_t from_step = region->stride_bytes / BYTES_PER_PIXEL;
    const uint32_t to_step = g_screen.mode.stride_bytes / BYTES_PER_PIXEL;
    uint32_t *to = (uint32_t *)g_screen.pixels + (size_t)region->y * to_step + region->x;
    for (uint32_t row = 0; row < region->height; ++row)
        copy_row(to + (size_t)row * to_step, from + (size_t)row * from_step, region->width);
    return BH_DISPLAY_RESULT_OK;
}

static uint32_t serve_lease(uint32_t opcode, const bh_broker_request_t *request, uint64_t client,
                            bh_broker_answer_t *answer) {
    /* The lease is the first field of each of these requests */
    const bh_lease_entry_t *lease = lease_of(client, request->release_lease.lease_handle);
    if (lease == NULL) return BH_DISPLAY_RESULT_PERMISSION_DENIED;
    uint32_t result;
    switch (opcode) {
    case BH_DISPLAY_BROKER_V2_OP_CREATE_BUFFER: return create_buffer(request, lease, answer);
    case BH_DISPLAY_BROKER_V2_OP_PRESENT_REGION: return present_region(request, lease);
    case BH_DISPLAY_BROKER_V2_OP_RELEASE_BUFFER:
        result = bh_compositor_release_buffer(&g_core, lease->handle,
                                              request->release_buffer.buffer_handle);
        break;
    default: result = bh_compositor_release_lease(&g_core, lease->handle); break;
    }
    close_released_buffers();
    return result;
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
    case BH_DISPLAY_BROKER_V2_OP_REQUEST_DISPLAY_LEASE: SIZES(RequestDisplayLease);
    case BH_DISPLAY_BROKER_V2_OP_RELEASE_DISPLAY_LEASE: SIZES(ReleaseDisplayLease);
    case BH_DISPLAY_BROKER_V2_OP_RELEASE_BUFFER: SIZES(ReleaseBuffer);
    case BH_DISPLAY_BROKER_V2_OP_CREATE_BUFFER: SIZES(CreateBuffer);
    case BH_DISPLAY_BROKER_V2_OP_PRESENT_REGION: SIZES(PresentRegion);
    case BH_DISPLAY_BROKER_V2_OP_PROVIDE_DISPLAY: SIZES(ProvideDisplay);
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
        answer->response.displays.display_count = g_screen.pixels != NULL ? 1U : 0U;
        answer->response.displays.display_handle_0 = g_screen.display;
        result = BH_DISPLAY_RESULT_OK;
        break;
    case BH_DISPLAY_BROKER_V2_OP_QUERY_DISPLAY_MODE: result = query_mode(request, answer); break;
    case BH_DISPLAY_BROKER_V2_OP_REQUEST_DISPLAY_LEASE:
        result = request_lease(request, client, answer);
        break;
    case BH_DISPLAY_BROKER_V2_OP_PROVIDE_DISPLAY:
        result = provide_display(request, envelope, answer);
        break;
    default: result = serve_lease(header->opcode, request, client, answer); break;
    }
    answer->response.result = result;
}
