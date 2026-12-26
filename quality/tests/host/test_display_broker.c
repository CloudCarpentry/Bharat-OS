/* What the display broker allows, with memory of this program instead of shared memory. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "broker.h"
#include <bharat/uapi/display/display_v2.h>
#include <bharat/uapi/display/lease.h>
#include <bharat/uapi/system/memory.h>

#define INIT 1U
#define DESKTOP 2U
#define OTHER 3U
#define WIDTH 16U
#define HEIGHT 8U
#define STEP 20U /* pixels from row to row: wider than the screen */
#define SCREEN_CAP 77U
#define ALL_RIGHTS (BHARAT_DISPLAY_RIGHT_LEASE | BHARAT_DISPLAY_RIGHT_WRITE | BHARAT_DISPLAY_RIGHT_PRESENT)

static uint32_t g_screen[STEP * HEIGHT];
static uint32_t g_pixels[BH_MEMORY_MAX_LENGTH / 4U];
static uint32_t g_opened, g_closed;
static bool g_no_memory, g_no_mapping;

bool bh_broker_memory_open(uint32_t slot, uint64_t length, uint32_t *out_cap, const void **out) {
    assert(slot < 32U && length % 4096U == 0U && length <= BH_MEMORY_MAX_LENGTH);
    if (g_no_memory) return false;
    *out_cap = 100U + g_opened++;
    *out = g_pixels;
    return true;
}
void bh_broker_memory_close(uint32_t cap) {
    assert(cap >= 100U);
    ++g_closed;
}
bool bh_broker_map_screen(uint32_t cap, uint64_t length, void **out) {
    assert(cap == SCREEN_CAP && length == 4096U);
    if (g_no_mapping) return false;
    *out = g_screen;
    return true;
}

static bh_broker_answer_t g_answer;
static uint32_t g_offered_cap;

/* The result of the operation. Requests that the broker does not even read end the test. */
static uint32_t ask(uint64_t client, uint32_t opcode, const void *request, uint32_t size) {
    const bharat_ipc_msg_header_t header = {.header_version = BHARAT_IPC_HEADER_VERSION_V1,
        .service_id = BH_DISPLAY_BROKER_SERVICE_ID, .interface_version = BH_DISPLAY_BROKER_VERSION,
        .opcode = opcode, .payload_size = size};
    const bh_ipc_receive_envelope_v1_t envelope = {
        .valid_fields = BH_IPC_ENVELOPE_F_SENDER_PROCESS_OBJECT,
        .sender_process_object_id = client, .authority_cap = g_offered_cap,
        .authority_object_type = g_offered_cap != 0U ? BH_IPC_AUTHORITY_TYPE_MEMORY : 0U};
    bh_broker_request_t copy = {0};
    memcpy(&copy, request, size);
    bh_broker_serve(&header, &copy, &envelope, &g_answer);
    assert(g_answer.status == BHARAT_IPC_STATUS_OK && g_answer.size != 0U);
    return g_answer.response.result;
}
#define ASK(client, operation, ...)                                                         \
    ask(client, BH_DISPLAY_BROKER_V2_OP_##operation, &(__VA_ARGS__), sizeof(__VA_ARGS__))

typedef bharat_display_broker_v2_ProvideDisplayReq_t provide_t;
typedef bharat_display_broker_v2_RequestDisplayLeaseReq_t lease_t;
typedef bharat_display_broker_v2_ReleaseDisplayLeaseReq_t unlease_t;
typedef bharat_display_broker_v2_CreateBufferReq_t buffer_t;
typedef bharat_display_broker_v2_ReleaseBufferReq_t unbuffer_t;
typedef bharat_display_broker_v2_PresentRegionReq_t region_t;
typedef bharat_display_broker_v2_QueryDisplayModeReq_t mode_t_;
typedef bharat_display_broker_v2_EnumerateDisplaysReq_t displays_t;

static void check_screen_is_taken_once(void) {
    const provide_t good = {.width = WIDTH, .height = HEIGHT, .stride_bytes = STEP * 4U,
        .pixel_format = BH_DISPLAY_FORMAT_XRGB8888, .length = 4096U};
    provide_t bad = good;
    assert(ASK(DESKTOP, ENUMERATE_DISPLAYS, (displays_t){0}) == BH_DISPLAY_RESULT_OK);
    assert(g_answer.response.displays.display_count == 0U);
    assert(ASK(INIT, PROVIDE_DISPLAY, good) == BH_DISPLAY_RESULT_INVALID_ARGUMENT); /* no memory */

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

static uint64_t find_display(void) {
    assert(ASK(DESKTOP, ENUMERATE_DISPLAYS, (displays_t){0}) == BH_DISPLAY_RESULT_OK);
    assert(g_answer.response.displays.display_count == 1U);
    const uint64_t display = g_answer.response.displays.display_handle_0;
    assert(ASK(DESKTOP, QUERY_DISPLAY_MODE, (mode_t_){.display_handle = display}) == 0U);
    assert(g_answer.response.mode.width == WIDTH && g_answer.response.mode.height == HEIGHT &&
           g_answer.response.mode.pixel_format == BH_DISPLAY_FORMAT_XRGB8888);
    assert(ASK(DESKTOP, QUERY_DISPLAY_MODE, (mode_t_){.display_handle = display + 1U}) ==
           BH_DISPLAY_RESULT_NOT_FOUND);
    return display;
}

static uint64_t lease_for(uint64_t client, uint64_t display, uint32_t rights) {
    assert(ASK(client, REQUEST_DISPLAY_LEASE,
               (lease_t){.display_handle = display, .requested_rights = rights}) == 0U);
    assert(g_answer.response.request_lease.granted_rights == rights);
    return g_answer.response.request_lease.lease_handle;
}

static void check_regions(uint64_t lease, uint64_t buffer) {
    for (uint32_t i = 0; i < sizeof(g_pixels) / 4U; ++i) g_pixels[i] = 0xC0000000U + i;
    memset(g_screen, 0, sizeof(g_screen));
    region_t region = {.lease_handle = lease, .buffer_handle = buffer, .x = 13U, .y = 6U,
                       .width = 3U, .height = 2U, .stride_bytes = 5U * 4U};
    assert(ASK(DESKTOP, PRESENT_REGION, region) == BH_DISPLAY_RESULT_OK);
    for (uint32_t y = 0; y < HEIGHT; ++y) {
        for (uint32_t x = 0; x < STEP; ++x) {
            const bool inside = x >= 13U && x < 16U && y >= 6U;
            assert(g_screen[y * STEP + x] == (inside ? 0xC0000000U + (y - 6U) * 5U + x - 13U : 0U));
        }
    }

    memset(g_screen, 0, sizeof(g_screen));
    const region_t good = region;
#define REFUSED(field, value)                                                            \
    region = good;                                                                       \
    region.field = (value);                                                              \
    assert(ASK(DESKTOP, PRESENT_REGION, region) == BH_DISPLAY_RESULT_INVALID_ARGUMENT)
    REFUSED(width, 4U);
    REFUSED(width, 0U);
    REFUSED(width, UINT32_MAX);
    REFUSED(height, 3U);
    REFUSED(height, 0U);
    REFUSED(x, WIDTH);
    REFUSED(x, UINT32_MAX - 1U);
    REFUSED(y, UINT32_MAX);
    REFUSED(stride_bytes, 8U);
    REFUSED(stride_bytes, 21U);
    REFUSED(stride_bytes, 4096U); /* the second row starts behind the buffer */
    REFUSED(stride_bytes, 0xFFFFFFFCU);
    for (uint32_t i = 0; i < STEP * HEIGHT; ++i) assert(g_screen[i] == 0U);

    region = good;
    assert(ASK(OTHER, PRESENT_REGION, region) == BH_DISPLAY_RESULT_PERMISSION_DENIED);
    region.buffer_handle = lease;
    assert(ASK(DESKTOP, PRESENT_REGION, region) == BH_DISPLAY_RESULT_INVALID_ARGUMENT);
}

static void check_clients_and_buffers(void) {
    const uint64_t display = find_display();
    assert(ASK(DESKTOP, REQUEST_DISPLAY_LEASE,
               (lease_t){.display_handle = display, .requested_rights = 1U << 30}) ==
           BH_DISPLAY_RESULT_PERMISSION_DENIED);
    const uint64_t lease = lease_for(DESKTOP, display, ALL_RIGHTS);
    assert(ASK(OTHER, REQUEST_DISPLAY_LEASE,
               (lease_t){.display_handle = display, .requested_rights = ALL_RIGHTS}) ==
           BH_DISPLAY_RESULT_BUSY);

    const buffer_t page = {.lease_handle = lease, .length = 100U};
    assert(ASK(OTHER, CREATE_BUFFER, page) == BH_DISPLAY_RESULT_PERMISSION_DENIED);
    assert(ASK(DESKTOP, CREATE_BUFFER, (buffer_t){.lease_handle = lease}) ==
           BH_DISPLAY_RESULT_INVALID_ARGUMENT);
    assert(ASK(DESKTOP, CREATE_BUFFER,
               (buffer_t){.lease_handle = lease, .length = BH_MEMORY_MAX_LENGTH + 1ULL}) ==
           BH_DISPLAY_RESULT_INVALID_ARGUMENT);
    assert(ASK(DESKTOP, CREATE_BUFFER,
               (buffer_t){.lease_handle = lease, .length = (1ULL << 32) + 100U}) ==
           BH_DISPLAY_RESULT_INVALID_ARGUMENT);
    g_no_memory = true;
    for (uint32_t i = 0; i < 100U; ++i) /* no failure may use up a slot */
        assert(ASK(DESKTOP, CREATE_BUFFER, page) == BH_DISPLAY_RESULT_NO_RESOURCES &&
               g_answer.cap_to_send == 0U);
    g_no_memory = false;

    assert(ASK(DESKTOP, CREATE_BUFFER, page) == BH_DISPLAY_RESULT_OK);
    assert(g_answer.cap_to_send == 100U && g_opened == 1U);
    const uint64_t buffer = g_answer.response.create_buffer.buffer_handle;
    check_regions(lease, buffer);

    const unbuffer_t back = {.lease_handle = lease, .buffer_handle = buffer};
    assert(ASK(OTHER, RELEASE_BUFFER, back) == BH_DISPLAY_RESULT_PERMISSION_DENIED);
    assert(g_closed == 0U);
    assert(ASK(DESKTOP, RELEASE_BUFFER, back) == BH_DISPLAY_RESULT_OK && g_closed == 1U);
    assert(ASK(DESKTOP, RELEASE_BUFFER, back) != BH_DISPLAY_RESULT_OK && g_closed == 1U);
    assert(ASK(DESKTOP, PRESENT_REGION, (region_t){.lease_handle = lease, .buffer_handle = buffer,
               .width = 1U, .height = 1U, .stride_bytes = 4U}) == BH_DISPLAY_RESULT_NOT_FOUND);

    /* The end of the lease ends the memory of all its buffers */
    uint32_t made = 0U;
    while (ASK(DESKTOP, CREATE_BUFFER, page) == BH_DISPLAY_RESULT_OK) ++made;
    assert(made == 32U && g_answer.response.result == BH_DISPLAY_RESULT_NO_RESOURCES);
    const unlease_t end = {.lease_handle = lease};
    assert(ASK(OTHER, RELEASE_DISPLAY_LEASE, end) == BH_DISPLAY_RESULT_PERMISSION_DENIED);
    assert(ASK(DESKTOP, RELEASE_DISPLAY_LEASE, end) == BH_DISPLAY_RESULT_OK);
    assert(g_closed == g_opened && g_opened == 33U);
    assert(ASK(DESKTOP, CREATE_BUFFER, page) == BH_DISPLAY_RESULT_PERMISSION_DENIED);

    /* The next program gets the screen, with no more than it asked for */
    const uint64_t second = lease_for(OTHER, display, BHARAT_DISPLAY_RIGHT_LEASE);
    assert(second != lease);
    assert(ASK(OTHER, CREATE_BUFFER, (buffer_t){.lease_handle = second, .length = 100U}) ==
           BH_DISPLAY_RESULT_PERMISSION_DENIED);
    assert(ASK(OTHER, PRESENT_REGION, (region_t){.lease_handle = second}) ==
           BH_DISPLAY_RESULT_PERMISSION_DENIED);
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
        .opcode = BH_DISPLAY_BROKER_V2_OP_RELEASE_BUFFER, .payload_size = sizeof(unbuffer_t)};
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
    bad.opcode = BH_DISPLAY_BROKER_V2_OP_PRESENT_SURFACE; /* there is no compositor */
    assert(status_of(bad, DESKTOP) == BHARAT_IPC_STATUS_ERR_OPCODE);
    bad.opcode = 0U;
    assert(status_of(bad, DESKTOP) == BHARAT_IPC_STATUS_ERR_OPCODE);
}

int main(void) {
    bh_broker_init();
    check_screen_is_taken_once();
    check_clients_and_buffers();
    check_messages();
    puts("Display broker tests passed");
    return 0;
}
