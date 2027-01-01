#pragma once
#include <stdint.h>

typedef enum {
    BH_DISPLAY_BROKER_V2_OP_ENUMERATE_DISPLAYS = 1,
    BH_DISPLAY_BROKER_V2_OP_QUERY_DISPLAY_MODE = 2,
    BH_DISPLAY_BROKER_V2_OP_QUERY_PLANE_CAPABILITIES = 3,
    BH_DISPLAY_BROKER_V2_OP_REQUEST_DISPLAY_LEASE = 4,
    BH_DISPLAY_BROKER_V2_OP_ACKNOWLEDGE_LEASE_REVOCATION = 5,
    BH_DISPLAY_BROKER_V2_OP_RELEASE_DISPLAY_LEASE = 6,
    BH_DISPLAY_BROKER_V2_OP_CREATE_SURFACE = 7,
    BH_DISPLAY_BROKER_V2_OP_DESTROY_SURFACE = 8,
    BH_DISPLAY_BROKER_V2_OP_REGISTER_BUFFER = 9,
    BH_DISPLAY_BROKER_V2_OP_RELEASE_BUFFER = 10,
    BH_DISPLAY_BROKER_V2_OP_ATTACH_BUFFER = 11,
    BH_DISPLAY_BROKER_V2_OP_PRESENT_SURFACE = 12,
    BH_DISPLAY_BROKER_V2_OP_RETIRE_PRESENTATION = 13,
    BH_DISPLAY_BROKER_V2_OP_QUERY_PRESENTATION_STATUS = 14,
    BH_DISPLAY_BROKER_V2_OP_CREATE_BUFFER = 15,
    BH_DISPLAY_BROKER_V2_OP_PRESENT_REGION = 16,
    BH_DISPLAY_BROKER_V2_OP_PROVIDE_DISPLAY = 17,
    BH_DISPLAY_BROKER_V2_OP_CREATE_WINDOW = 18,
    BH_DISPLAY_BROKER_V2_OP_DESTROY_WINDOW = 19,
    BH_DISPLAY_BROKER_V2_OP_NEXT_WINDOW_EVENTS = 20,
    BH_DISPLAY_BROKER_V2_OP_SET_TEXT_INPUT = 21,
    BH_DISPLAY_BROKER_V2_OP_QUERY_WINDOW = 22,
    BH_DISPLAY_BROKER_V2_OP_CONTROL_WINDOW = 23,
    BH_DISPLAY_BROKER_V2_OP_SET_DESKTOP_FRONT = 24,
    BH_DISPLAY_BROKER_V2_OP_SET_THEME = 25,
    BH_DISPLAY_BROKER_V2_OP_PROVIDE_GPU = 26,
    BH_DISPLAY_BROKER_V2_OP_PROVIDE_GPU_MEMORY = 27,
} bh_display_broker_v2_opcode_t;

typedef struct {
    uint32_t dummy;
} bharat_display_broker_v2_EnumerateDisplaysReq_t;

typedef struct {
    uint32_t result;
    uint32_t display_count;
    uint64_t display_handle_0;
    uint64_t display_handle_1;
    uint64_t display_handle_2;
    uint64_t display_handle_3;
} bharat_display_broker_v2_EnumerateDisplaysResp_t;

typedef struct {
    uint64_t display_handle;
} bharat_display_broker_v2_QueryDisplayModeReq_t;

typedef struct {
    uint32_t result;
    uint32_t width;
    uint32_t height;
    uint32_t refresh_hz;
    uint32_t pixel_format;
    uint32_t flags;
} bharat_display_broker_v2_QueryDisplayModeResp_t;

typedef struct {
    uint64_t display_handle;
    uint32_t plane_id;
    uint32_t reserved;
} bharat_display_broker_v2_QueryPlaneCapabilitiesReq_t;

typedef struct {
    uint32_t result;
    uint32_t supported_formats_mask;
    uint32_t min_width;
    uint32_t min_height;
    uint32_t max_width;
    uint32_t max_height;
    uint32_t scaling_support;
    uint32_t rotation_support;
    uint32_t secure_overlay_support;
    uint32_t cursor_plane_support;
    uint32_t direct_scanout_support;
    uint32_t z_order_min;
    uint32_t z_order_max;
} bharat_display_broker_v2_QueryPlaneCapabilitiesResp_t;

typedef struct {
    uint64_t display_handle;
    uint32_t requested_rights;
    uint32_t reserved;
} bharat_display_broker_v2_RequestDisplayLeaseReq_t;

typedef struct {
    uint32_t result;
    uint32_t granted_rights;
    uint64_t lease_handle;
} bharat_display_broker_v2_RequestDisplayLeaseResp_t;

typedef struct {
    uint64_t lease_handle;
} bharat_display_broker_v2_AcknowledgeLeaseRevocationReq_t;

typedef struct {
    uint32_t result;
    uint32_t reserved;
} bharat_display_broker_v2_AcknowledgeLeaseRevocationResp_t;

typedef struct {
    uint64_t lease_handle;
} bharat_display_broker_v2_ReleaseDisplayLeaseReq_t;

typedef struct {
    uint32_t result;
    uint32_t reserved;
} bharat_display_broker_v2_ReleaseDisplayLeaseResp_t;

typedef struct {
    uint64_t lease_handle;
    uint32_t width;
    uint32_t height;
    uint32_t z_order;
    uint32_t reserved;
} bharat_display_broker_v2_CreateSurfaceReq_t;

typedef struct {
    uint32_t result;
    uint32_t reserved;
    uint64_t surface_handle;
} bharat_display_broker_v2_CreateSurfaceResp_t;

typedef struct {
    uint64_t lease_handle;
    uint64_t surface_handle;
} bharat_display_broker_v2_DestroySurfaceReq_t;

typedef struct {
    uint32_t result;
    uint32_t reserved;
} bharat_display_broker_v2_DestroySurfaceResp_t;

typedef struct {
    uint64_t lease_handle;
    uint32_t width;
    uint32_t height;
    uint32_t pixel_format;
    uint32_t usage_flags;
    uint32_t memory_domain;
    uint32_t plane_count;
    uint64_t total_size_bytes;
    uint64_t modifier;
    uint64_t plane0_offset_bytes;
    uint64_t plane0_size_bytes;
    uint32_t plane0_stride_bytes;
    uint32_t plane0_reserved;
    uint64_t plane1_offset_bytes;
    uint64_t plane1_size_bytes;
    uint32_t plane1_stride_bytes;
    uint32_t plane1_reserved;
    uint64_t plane2_offset_bytes;
    uint64_t plane2_size_bytes;
    uint32_t plane2_stride_bytes;
    uint32_t plane2_reserved;
    uint64_t plane3_offset_bytes;
    uint64_t plane3_size_bytes;
    uint32_t plane3_stride_bytes;
    uint32_t plane3_reserved;
} bharat_display_broker_v2_RegisterBufferReq_t;

typedef struct {
    uint32_t result;
    uint32_t reserved;
    uint64_t buffer_handle;
} bharat_display_broker_v2_RegisterBufferResp_t;

typedef struct {
    uint64_t lease_handle;
    uint64_t buffer_handle;
} bharat_display_broker_v2_ReleaseBufferReq_t;

typedef struct {
    uint32_t result;
    uint32_t reserved;
} bharat_display_broker_v2_ReleaseBufferResp_t;

typedef struct {
    uint64_t lease_handle;
    uint64_t surface_handle;
    uint64_t buffer_handle;
} bharat_display_broker_v2_AttachBufferReq_t;

typedef struct {
    uint32_t result;
    uint32_t reserved;
} bharat_display_broker_v2_AttachBufferResp_t;

typedef struct {
    uint64_t lease_handle;
    uint64_t surface_handle;
    uint64_t buffer_handle;
    uint64_t acquire_fence_handle;
    uint64_t deadline_ns;
} bharat_display_broker_v2_PresentSurfaceReq_t;

typedef struct {
    uint32_t result;
    uint32_t direct_scanout_reason;
    uint64_t release_fence_handle;
} bharat_display_broker_v2_PresentSurfaceResp_t;

typedef struct {
    uint64_t lease_handle;
    uint64_t surface_handle;
} bharat_display_broker_v2_RetirePresentationReq_t;

typedef struct {
    uint32_t result;
    uint32_t reserved;
} bharat_display_broker_v2_RetirePresentationResp_t;

typedef struct {
    uint64_t lease_handle;
    uint64_t surface_handle;
} bharat_display_broker_v2_QueryPresentationStatusReq_t;

typedef struct {
    uint32_t result;
    uint32_t presentation_state;
    uint64_t active_buffer_handle;
    uint64_t frame_counter;
} bharat_display_broker_v2_QueryPresentationStatusResp_t;

/* The answer carries a capability to the memory of the buffer, which the client maps and
 * draws into. It is zeroed, and its length is the requested one in whole pages. A window has
 * one buffer. */
typedef struct {
    uint64_t lease_handle; /* of the window */
    uint64_t length; /* bytes, at most BH_MEMORY_MAX_LENGTH */
} bharat_display_broker_v2_CreateBufferReq_t;

typedef struct {
    uint32_t result;
    uint32_t reserved;
    uint64_t buffer_handle;
} bharat_display_broker_v2_CreateBufferResp_t;

/* Copies width x height pixels from the start of the buffer to x, y in the window. The
 * buffer is free for new pixels when the answer arrives. The first one shows the window. */
typedef struct {
    uint64_t lease_handle; /* of the window */
    uint64_t buffer_handle;
    uint32_t x;
    uint32_t y;
    uint32_t width;
    uint32_t height;
    uint32_t stride_bytes; /* from one row to the next in the buffer */
    uint32_t reserved;
} bharat_display_broker_v2_PresentRegionReq_t;

typedef struct {
    uint32_t result;
    uint32_t reserved;
} bharat_display_broker_v2_PresentRegionResp_t;

/* From init, with the capability to the memory of the screen. Accepted once. */
typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t stride_bytes;
    uint32_t pixel_format;
    uint64_t length;
} bharat_display_broker_v2_ProvideDisplayReq_t;

typedef struct {
    uint32_t result;
    uint32_t reserved;
} bharat_display_broker_v2_ProvideDisplayResp_t;

/* The whole screen, below all other windows and without a frame. There is one, for the first
 * program that asks, and its size must be that of the display. */
#define BH_WINDOW_FLAG_DESKTOP 1U

/* Comes with a send capability to an endpoint that the client keeps open as long as it wants
 * the window. The broker never expects anybody to receive: when the endpoint is closed, the
 * program has ended, and its windows go away. */
typedef struct {
    uint32_t width; /* without the frame */
    uint32_t height;
    uint32_t flags;
    uint32_t reserved;
    char title[32]; /* ASCII, ends with 0 */
} bharat_display_broker_v2_CreateWindowReq_t;

typedef struct {
    uint32_t result;
    uint32_t reserved;
    uint64_t window_handle;
} bharat_display_broker_v2_CreateWindowResp_t;

typedef struct {
    uint64_t window_handle;
} bharat_display_broker_v2_DestroyWindowReq_t;

typedef struct {
    uint32_t result;
    uint32_t reserved;
} bharat_display_broker_v2_DestroyWindowResp_t;

/* The fields and values of bh_input_service_event_t, where the positions of the pointer and
 * of the fingers cover the window without its frame */
typedef struct {
    uint16_t type;
    uint16_t code;
    int32_t value;
} bharat_display_broker_v2_WindowEvent_t;

/* The broker sends this message to the endpoint that came with CREATE_WINDOW, without expecting an
 * answer, when there are events for the window. After that it says nothing until
 * NEXT_WINDOW_EVENTS gave fewer events than asked for. A program need not receive it. */
#define BH_WINDOW_EVENTS_WAITING UINT32_C(0x100)

/* Another type: an event about the window itself */
#define BH_WINDOW_EVENT 0x8000U
/* The user wants to close the window. A program that does not do it soon loses the window. */
#define BH_WINDOW_EVENT_CLOSE 1U
/* value: the theme that the user chose, BH_WINDOW_THEME_*. Also for a new window, unless it is
 * the dark one. */
#define BH_WINDOW_EVENT_THEME 2U
/* The next two are for the desktop only. A window opened, closed, or got the focus. */
#define BH_WINDOW_EVENT_LIST_CHANGED 3U
/* The user pressed the Super key alone, which asks for the menu */
#define BH_WINDOW_EVENT_MENU 4U

#define BH_WINDOW_THEME_DARK 0U
#define BH_WINDOW_THEME_LIGHT 1U
#define BH_WINDOW_THEME_HIGH_CONTRAST 2U
#define BH_WINDOW_THEME_MONOCHROME 3U
#define BH_WINDOW_THEME_COUNT 4U

/* Takes the oldest events of the window, without waiting */
typedef struct {
    uint64_t window_handle;
    uint32_t max_events; /* 1 to 8 */
    uint32_t reserved;
} bharat_display_broker_v2_NextWindowEventsReq_t;

typedef struct {
    uint32_t result; /* NOT_FOUND: the window has gone away */
    uint32_t event_count;
    bharat_display_broker_v2_WindowEvent_t events[8];
} bharat_display_broker_v2_NextWindowEventsResp_t;

/* Says if keys would write something now. When a finger touches such a window, the keyboard
 * on the screen comes. Its keys arrive like those of a real keyboard. */
typedef struct {
    uint64_t window_handle;
    uint32_t wants_text; /* 0 or 1 */
    uint32_t reserved;
} bharat_display_broker_v2_SetTextInputReq_t;

typedef struct {
    uint32_t result;
    uint32_t reserved;
} bharat_display_broker_v2_SetTextInputResp_t;

/* What follows is for the desktop only, and other programs get PERMISSION_DENIED. In each
 * request window_handle is the window of the caller. */

#define BH_WINDOW_STATE_FOCUSED 1U
#define BH_WINDOW_STATE_MINIMIZED 2U
#define BH_WINDOW_STATE_CLOSING 4U /* the user closed it, and the program has not reacted yet */
#define BH_WINDOW_PLACES 8U        /* so many windows can be open, with the desktop */

/* Tells which window has this place. NOT_FOUND: none, or not one that the user sees. */
typedef struct {
    uint64_t window_handle;
    uint32_t place; /* 0 to BH_WINDOW_PLACES - 1 */
    uint32_t reserved;
} bharat_display_broker_v2_QueryWindowReq_t;

typedef struct {
    uint32_t result;
    uint32_t state;  /* BH_WINDOW_STATE_* */
    uint64_t target; /* names the window for ControlWindow, and gives no other right to it */
    char title[32];
} bharat_display_broker_v2_QueryWindowResp_t;

#define BH_WINDOW_ACTION_ACTIVATE 1U /* shows it again if necessary, and gives it the focus */
#define BH_WINDOW_ACTION_MINIMIZE 2U
#define BH_WINDOW_ACTION_CLOSE 3U /* like the close button */

typedef struct {
    uint64_t window_handle;
    uint64_t target; /* or window_handle, to give the focus to the desktop */
    uint32_t action;
    uint32_t reserved;
} bharat_display_broker_v2_ControlWindowReq_t;

typedef struct {
    uint32_t result;
    uint32_t reserved;
} bharat_display_broker_v2_ControlWindowResp_t;

/* Which parts of the desktop are above all windows: a panel at the bottom, as wide as the
 * screen, and a menu. A click there does not take the focus from a window. While there is a
 * panel, windows can be minimized. */
typedef struct {
    uint64_t window_handle;
    uint32_t panel_height; /* 0: none */
    uint32_t menu_x;
    uint32_t menu_y;
    uint32_t menu_width; /* 0: none */
    uint32_t menu_height;
    uint32_t reserved;
} bharat_display_broker_v2_SetDesktopFrontReq_t;

typedef struct {
    uint32_t result;
    uint32_t reserved;
} bharat_display_broker_v2_SetDesktopFrontResp_t;

/* Changes the colours of the frames and of the keyboard, and tells it to all programs */
typedef struct {
    uint64_t window_handle;
    uint32_t theme;
    uint32_t reserved;
} bharat_display_broker_v2_SetThemeReq_t;

typedef struct {
    uint32_t result;
    uint32_t reserved;
} bharat_display_broker_v2_SetThemeResp_t;

/* Instead of ProvideDisplay: a virtio GPU, which the broker drives itself. This message
 * carries the capability for its registers, and ProvideGpuMemory the one for the memory. The
 * fields are those of bh_boot_input_device_t. */
typedef struct {
    uint64_t registers_length;
    uint64_t dma_address;
    uint32_t common_offset;
    uint32_t notify_offset;
    uint32_t notify_multiplier;
    uint32_t dma_length;
} bharat_display_broker_v2_ProvideGpuReq_t;

typedef struct {
    uint32_t result;
    uint32_t reserved;
} bharat_display_broker_v2_ProvideGpuResp_t;

typedef struct {
    uint32_t reserved_0;
    uint32_t reserved_1;
} bharat_display_broker_v2_ProvideGpuMemoryReq_t;

typedef struct {
    uint32_t result;
    uint32_t reserved;
} bharat_display_broker_v2_ProvideGpuMemoryResp_t;

_Static_assert(sizeof(bharat_display_broker_v2_ProvideGpuReq_t) == 32, "ProvideGpuReq size");
_Static_assert(sizeof(bharat_display_broker_v2_ProvideGpuResp_t) == 8, "ProvideGpuResp size");
_Static_assert(sizeof(bharat_display_broker_v2_ProvideGpuMemoryReq_t) == 8, "ProvideGpuMemoryReq size");
_Static_assert(sizeof(bharat_display_broker_v2_ProvideGpuMemoryResp_t) == 8, "ProvideGpuMemoryResp size");

_Static_assert(sizeof(bharat_display_broker_v2_QueryWindowReq_t) == 16, "QueryWindowReq size");
_Static_assert(sizeof(bharat_display_broker_v2_QueryWindowResp_t) == 48, "QueryWindowResp size");
_Static_assert(sizeof(bharat_display_broker_v2_ControlWindowReq_t) == 24, "ControlWindowReq size");
_Static_assert(sizeof(bharat_display_broker_v2_ControlWindowResp_t) == 8, "ControlWindowResp size");
_Static_assert(sizeof(bharat_display_broker_v2_SetDesktopFrontReq_t) == 32, "SetDesktopFrontReq size");
_Static_assert(sizeof(bharat_display_broker_v2_SetDesktopFrontResp_t) == 8, "SetDesktopFrontResp size");
_Static_assert(sizeof(bharat_display_broker_v2_SetThemeReq_t) == 16, "SetThemeReq size");
_Static_assert(sizeof(bharat_display_broker_v2_SetThemeResp_t) == 8, "SetThemeResp size");
_Static_assert(sizeof(bharat_display_broker_v2_WindowEvent_t) == 8, "WindowEvent size");
_Static_assert(sizeof(bharat_display_broker_v2_CreateWindowReq_t) == 48, "CreateWindowReq size");
_Static_assert(sizeof(bharat_display_broker_v2_CreateWindowResp_t) == 16, "CreateWindowResp size");
_Static_assert(sizeof(bharat_display_broker_v2_DestroyWindowReq_t) == 8, "DestroyWindowReq size");
_Static_assert(sizeof(bharat_display_broker_v2_DestroyWindowResp_t) == 8, "DestroyWindowResp size");
_Static_assert(sizeof(bharat_display_broker_v2_NextWindowEventsReq_t) == 16, "NextWindowEventsReq size");
_Static_assert(sizeof(bharat_display_broker_v2_NextWindowEventsResp_t) == 72, "NextWindowEventsResp size");
_Static_assert(sizeof(bharat_display_broker_v2_SetTextInputReq_t) == 16, "SetTextInputReq size");
_Static_assert(sizeof(bharat_display_broker_v2_SetTextInputResp_t) == 8, "SetTextInputResp size");
_Static_assert(sizeof(bharat_display_broker_v2_CreateBufferReq_t) == 16, "CreateBufferReq size");
_Static_assert(sizeof(bharat_display_broker_v2_CreateBufferResp_t) == 16, "CreateBufferResp size");
_Static_assert(sizeof(bharat_display_broker_v2_PresentRegionReq_t) == 40, "PresentRegionReq size");
_Static_assert(sizeof(bharat_display_broker_v2_PresentRegionResp_t) == 8, "PresentRegionResp size");
_Static_assert(sizeof(bharat_display_broker_v2_ProvideDisplayReq_t) == 24, "ProvideDisplayReq size");
_Static_assert(sizeof(bharat_display_broker_v2_ProvideDisplayResp_t) == 8, "ProvideDisplayResp size");
