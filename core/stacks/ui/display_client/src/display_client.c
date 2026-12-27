/* SPDX-License-Identifier: MIT */
#include "bharat_display_client.h"

#include <stddef.h>
#include <string.h>

#include "bharat/uapi/display/bharat_display_broker_v2_types.h"
#include <bharat/ipc/ipc.h>
#include <bharat/namesvc/client.h>
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/init/bootstrap.h>
#include <bharat/uapi/syscall/bh_syscall.h>
#include <bharat/uapi/syscall/bh_syscall_numbers.h>
#include <bharat/uapi/system/memory.h>
#include <bharat/vm/memory.h>
#include <ipc_user.h>

#define DISPLAY_SERVICE_NAME "display_broker"
#define DISPLAY_SERVICE_ID UINT32_C(23)
#define DISPLAY_INTERFACE_VERSION UINT32_C(2)

_Static_assert(sizeof(bharat_display_broker_v2_WindowEvent_t) ==
                   sizeof(bh_input_service_event_t),
               "window events are input events");

/* A place in the program that nothing else uses */
#define BUFFER_ADDRESS UINT64_C(0x70000000)

static bharat_ipc_endpoint_t g_display_endpoint = BHARAT_CAP_INVALID_HANDLE;

static bh_display_result_t connect_display_broker(void) {
  bharat_service_id_t service_id = 0;
  uint32_t interface_version = 0;

  if (g_display_endpoint != BHARAT_CAP_INVALID_HANDLE) {
    return BH_DISPLAY_RESULT_OK;
  }
  if (namesvc_lookup(DISPLAY_SERVICE_NAME, &service_id, &g_display_endpoint,
                     &interface_version) != 0 ||
      service_id != DISPLAY_SERVICE_ID ||
      interface_version < DISPLAY_INTERFACE_VERSION ||
      g_display_endpoint == BHARAT_CAP_INVALID_HANDLE) {
    g_display_endpoint = BHARAT_CAP_INVALID_HANDLE;
    return BH_DISPLAY_RESULT_NOT_FOUND;
  }
  return BH_DISPLAY_RESULT_OK;
}

/* endpoint_cap: 0, or an endpoint that the broker may send to */
static bh_display_result_t call_with_endpoint(uint32_t opcode, const void *request,
                                              uint32_t request_size, void *response,
                                              uint32_t response_size,
                                              uint32_t *out_cap,
                                              uint32_t endpoint_cap) {
  const bharat_ipc_msg_header_t request_header = {
      .header_version = BHARAT_IPC_HEADER_VERSION_V1,
      .service_id = DISPLAY_SERVICE_ID,
      .interface_version = DISPLAY_INTERFACE_VERSION,
      .opcode = opcode,
      .payload_size = request_size,
      .capability_transfer = endpoint_cap,
  };
  bharat_ipc_msg_header_t response_header = {0};

  if (out_cap != NULL) {
    *out_cap = 0;
  }
  const bh_display_result_t connected = connect_display_broker();
  if (connected != BH_DISPLAY_RESULT_OK) {
    return connected;
  }
  if (bharat_ipc_call_cap_ex(g_display_endpoint, &request_header, request,
                             endpoint_cap != 0 ? BH_CAP_RIGHT_ENDPOINT_SEND : 0U,
                             &response_header, response, response_size,
                             UINT64_MAX) != 0) {
    return BH_DISPLAY_RESULT_INTERNAL;
  }
  if (response_header.capability_transfer != 0) {
    if (out_cap != NULL) {
      *out_cap = (uint32_t)response_header.capability_transfer;
    } else {
      (void)bh_shared_close((uint32_t)response_header.capability_transfer);
    }
  }
  if (response_header.status != BHARAT_STATUS_OK ||
      response_header.payload_size != response_size) {
    return BH_DISPLAY_RESULT_INTERNAL;
  }
  return BH_DISPLAY_RESULT_OK;
}

bh_display_result_t bh_display_client_call(uint32_t opcode, const void *request,
                                           uint32_t request_size, void *response,
                                           uint32_t response_size,
                                           uint32_t *out_cap) {
  return call_with_endpoint(opcode, request, request_size, response, response_size,
                            out_cap, 0U);
}

static bh_display_result_t display_size(uint32_t *out_width, uint32_t *out_height) {
  const bharat_display_broker_v2_EnumerateDisplaysReq_t enumerate_request = {0};
  bharat_display_broker_v2_EnumerateDisplaysResp_t displays = {0};
  bharat_display_broker_v2_QueryDisplayModeReq_t mode_request = {0};
  bharat_display_broker_v2_QueryDisplayModeResp_t mode = {0};
  bh_display_result_t result = bh_display_client_call(
      BH_DISPLAY_BROKER_V2_OP_ENUMERATE_DISPLAYS, &enumerate_request,
      sizeof(enumerate_request), &displays, sizeof(displays), NULL);

  if (result != BH_DISPLAY_RESULT_OK) {
    return result;
  }
  if (displays.result != BH_DISPLAY_RESULT_OK || displays.display_count == 0) {
    return BH_DISPLAY_RESULT_NOT_FOUND;
  }
  mode_request.display_handle = displays.display_handle_0;
  result = bh_display_client_call(BH_DISPLAY_BROKER_V2_OP_QUERY_DISPLAY_MODE,
                                  &mode_request, sizeof(mode_request), &mode,
                                  sizeof(mode), NULL);
  if (result != BH_DISPLAY_RESULT_OK || mode.result != BH_DISPLAY_RESULT_OK) {
    return result != BH_DISPLAY_RESULT_OK ? result : (bh_display_result_t)mode.result;
  }
  if (mode.width == 0 || mode.height == 0 ||
      mode.pixel_format != BH_DISPLAY_FORMAT_XRGB8888) {
    return BH_DISPLAY_RESULT_FORMAT_UNSUPPORTED;
  }
  *out_width = mode.width;
  *out_height = mode.height;
  return BH_DISPLAY_RESULT_OK;
}

/* An endpoint where the broker says that there are events. It can send as long as this program
 * has the endpoint open. The kernel closes it when the program ends, however it does, and then
 * the broker removes the window. The capability of the broker is made from g_life_send, so that
 * stays open too. */
static uint32_t g_life_send, g_life_receive;

static void end_life(void) {
  (void)bharat_ipc_endpoint_close(g_life_send);
  (void)bharat_ipc_endpoint_close(g_life_receive);
  g_life_send = g_life_receive = 0;
}

bh_display_result_t bh_client_window_open(const char *title, uint32_t width,
                                          uint32_t height, bh_client_window_t *out) {
  bharat_display_broker_v2_CreateWindowReq_t request = {0};
  bharat_display_broker_v2_CreateWindowResp_t response = {0};
  bh_display_result_t result;

  if (out == NULL) {
    return BH_DISPLAY_RESULT_INVALID_ARGUMENT;
  }
  *out = (bh_client_window_t){0};
  if (title == NULL) {
    request.flags = BH_WINDOW_FLAG_DESKTOP;
    result = display_size(&width, &height);
    if (result != BH_DISPLAY_RESULT_OK) {
      return result;
    }
  }
  request.width = width;
  request.height = height;
  for (size_t i = 0; title != NULL && title[i] != '\0' && i < sizeof(request.title) - 1U; ++i) {
    request.title[i] = title[i];
  }
  if (g_life_receive != 0) {
    return BH_DISPLAY_RESULT_BUSY; /* one window for each program */
  }
  if (ipc_endpoint_create(&g_life_send, &g_life_receive) != 0) {
    return BH_DISPLAY_RESULT_NO_RESOURCES;
  }
  result = call_with_endpoint(BH_DISPLAY_BROKER_V2_OP_CREATE_WINDOW, &request,
                              sizeof(request), &response, sizeof(response), NULL,
                              g_life_send);
  if (result == BH_DISPLAY_RESULT_OK) {
    result = (bh_display_result_t)response.result;
  }
  if (result != BH_DISPLAY_RESULT_OK) {
    end_life();
    return result;
  }
  *out = (bh_client_window_t){
      .handle = response.window_handle, .width = width, .height = height};
  return BH_DISPLAY_RESULT_OK;
}

bh_display_result_t bh_client_window_close(bh_client_window_t *window) {
  const bharat_display_broker_v2_DestroyWindowReq_t request = {
      .window_handle = window->handle,
  };
  bharat_display_broker_v2_DestroyWindowResp_t response = {0};
  const bh_display_result_t result = bh_display_client_call(
      BH_DISPLAY_BROKER_V2_OP_DESTROY_WINDOW, &request, sizeof(request),
      &response, sizeof(response), NULL);

  end_life();
  *window = (bh_client_window_t){0};
  return result == BH_DISPLAY_RESULT_OK ? (bh_display_result_t)response.result
                                        : result;
}

bh_display_result_t bh_client_create_buffer(const bh_client_window_t *window,
                                            uint32_t length, uint64_t *out_buffer,
                                            void **out_pixels) {
  const bharat_display_broker_v2_CreateBufferReq_t request = {
      .lease_handle = window->handle,
      .length = length,
  };
  bharat_display_broker_v2_CreateBufferResp_t response = {0};
  const bharat_user_startup_t *startup = bharat_runtime_get_startup();
  uint32_t memory_cap = 0;
  bh_display_result_t result;

  if (startup == NULL || out_buffer == NULL || out_pixels == NULL) {
    return BH_DISPLAY_RESULT_INVALID_ARGUMENT;
  }
  result = bh_display_client_call(BH_DISPLAY_BROKER_V2_OP_CREATE_BUFFER, &request,
                                  sizeof(request), &response, sizeof(response),
                                  &memory_cap);
  if (result == BH_DISPLAY_RESULT_OK) {
    result = (bh_display_result_t)response.result;
  }
  if (result == BH_DISPLAY_RESULT_OK && memory_cap == 0) {
    result = BH_DISPLAY_RESULT_INTERNAL;
  }
  if (result == BH_DISPLAY_RESULT_OK &&
      bh_shared_map((uint32_t)startup->bootstrap.self_process_cap, memory_cap,
                    BUFFER_ADDRESS, ((uint64_t)length + 4095U) & ~UINT64_C(4095),
                    BH_VM_PROT_READ | BH_VM_PROT_WRITE, out_pixels) != 0) {
    result = BH_DISPLAY_RESULT_NO_RESOURCES;
  }
  if (result != BH_DISPLAY_RESULT_OK) {
    if (memory_cap != 0) {
      (void)bh_shared_close(memory_cap);
    }
    return result;
  }
  *out_buffer = response.buffer_handle;
  return BH_DISPLAY_RESULT_OK;
}

bh_display_result_t bh_client_present_region(const bh_client_window_t *window,
                                             uint64_t buffer,
                                             const bh_client_region_t *region,
                                             uint32_t stride_bytes) {
  const bharat_display_broker_v2_PresentRegionReq_t request = {
      .lease_handle = window->handle,
      .buffer_handle = buffer,
      .x = region->x,
      .y = region->y,
      .width = region->width,
      .height = region->height,
      .stride_bytes = stride_bytes,
  };
  bharat_display_broker_v2_PresentRegionResp_t response = {0};
  const bh_display_result_t result = bh_display_client_call(
      BH_DISPLAY_BROKER_V2_OP_PRESENT_REGION, &request, sizeof(request),
      &response, sizeof(response), NULL);
  return result == BH_DISPLAY_RESULT_OK ? (bh_display_result_t)response.result
                                        : result;
}

bh_display_result_t bh_client_window_events(const bh_client_window_t *window,
                                            bh_input_service_event_t *out_events,
                                            uint32_t max_events, uint32_t *out_count) {
  const bharat_display_broker_v2_NextWindowEventsReq_t request = {
      .window_handle = window->handle,
      .max_events = max_events < BH_INPUT_SERVICE_MAX_EVENTS
                        ? max_events
                        : BH_INPUT_SERVICE_MAX_EVENTS,
  };
  bharat_display_broker_v2_NextWindowEventsResp_t response = {0};
  bh_display_result_t result = bh_display_client_call(
      BH_DISPLAY_BROKER_V2_OP_NEXT_WINDOW_EVENTS, &request, sizeof(request),
      &response, sizeof(response), NULL);

  *out_count = 0;
  if (result == BH_DISPLAY_RESULT_OK) {
    result = (bh_display_result_t)response.result;
  }
  if (result != BH_DISPLAY_RESULT_OK || response.event_count > request.max_events) {
    return result != BH_DISPLAY_RESULT_OK ? result : BH_DISPLAY_RESULT_INTERNAL;
  }
  memcpy(out_events, response.events, response.event_count * sizeof(out_events[0]));
  *out_count = response.event_count;
  return BH_DISPLAY_RESULT_OK;
}

bool bh_client_wait_for_events(uint32_t milliseconds) {
  bharat_ipc_msg_header_t header = {0};
  const int32_t status =
      bharat_ipc_recv_ex(g_life_receive, &header, NULL, 0U, milliseconds);

  if (status != BHARAT_IPC_STATUS_OK && status != BHARAT_IPC_STATUS_ERR_TIMEOUT &&
      status != BHARAT_IPC_STATUS_ERR_BUSY) {
    /* Without the endpoint there is nothing to hear, but a caller in a loop must not spin */
    bharat_syscall(BH_SYS_SCHED_SLEEP, (long)milliseconds, 0, 0, 0, 0, 0);
  }
  return status == BHARAT_IPC_STATUS_OK && header.opcode == BH_WINDOW_EVENTS_WAITING;
}

bh_display_result_t bh_client_window_set_text_input(const bh_client_window_t *window,
                                                    bool wants_text) {
  const bharat_display_broker_v2_SetTextInputReq_t request = {
      .window_handle = window->handle,
      .wants_text = wants_text ? 1U : 0U,
  };
  bharat_display_broker_v2_SetTextInputResp_t response = {0};
  const bh_display_result_t result = bh_display_client_call(
      BH_DISPLAY_BROKER_V2_OP_SET_TEXT_INPUT, &request, sizeof(request),
      &response, sizeof(response), NULL);

  return result == BH_DISPLAY_RESULT_OK ? (bh_display_result_t)response.result
                                        : result;
}

uint32_t bh_client_list_windows(const bh_client_window_t *desktop,
                                bh_client_other_window_t *out) {
  uint32_t count = 0;

  for (uint32_t place = 0; place < BH_WINDOW_PLACES; ++place) {
    const bharat_display_broker_v2_QueryWindowReq_t request = {
        .window_handle = desktop->handle, .place = place};
    bharat_display_broker_v2_QueryWindowResp_t response = {0};
    if (bh_display_client_call(BH_DISPLAY_BROKER_V2_OP_QUERY_WINDOW, &request,
                               sizeof(request), &response, sizeof(response),
                               NULL) != BH_DISPLAY_RESULT_OK ||
        response.result != BH_DISPLAY_RESULT_OK) {
      continue;
    }
    out[count].handle = response.target;
    out[count].state = response.state;
    memcpy(out[count].title, response.title, sizeof(response.title));
    out[count++].title[sizeof(response.title) - 1U] = '\0';
  }
  return count;
}

bh_display_result_t bh_client_control_window(const bh_client_window_t *desktop,
                                             uint64_t handle, uint32_t action) {
  const bharat_display_broker_v2_ControlWindowReq_t request = {
      .window_handle = desktop->handle, .target = handle, .action = action};
  bharat_display_broker_v2_ControlWindowResp_t response = {0};
  const bh_display_result_t result = bh_display_client_call(
      BH_DISPLAY_BROKER_V2_OP_CONTROL_WINDOW, &request, sizeof(request),
      &response, sizeof(response), NULL);

  return result == BH_DISPLAY_RESULT_OK ? (bh_display_result_t)response.result
                                        : result;
}

bh_display_result_t bh_client_set_desktop_front(const bh_client_window_t *desktop,
                                                uint32_t panel_height,
                                                const bh_client_region_t *menu) {
  bharat_display_broker_v2_SetDesktopFrontReq_t request = {
      .window_handle = desktop->handle, .panel_height = panel_height};
  bharat_display_broker_v2_SetDesktopFrontResp_t response = {0};
  bh_display_result_t result;

  if (menu != NULL) {
    request.menu_x = menu->x;
    request.menu_y = menu->y;
    request.menu_width = menu->width;
    request.menu_height = menu->height;
  }
  result = bh_display_client_call(BH_DISPLAY_BROKER_V2_OP_SET_DESKTOP_FRONT,
                                  &request, sizeof(request), &response,
                                  sizeof(response), NULL);
  return result == BH_DISPLAY_RESULT_OK ? (bh_display_result_t)response.result
                                        : result;
}

bh_display_result_t bh_client_set_theme(const bh_client_window_t *desktop, uint32_t theme) {
  const bharat_display_broker_v2_SetThemeReq_t request = {
      .window_handle = desktop->handle, .theme = theme};
  bharat_display_broker_v2_SetThemeResp_t response = {0};
  const bh_display_result_t result = bh_display_client_call(
      BH_DISPLAY_BROKER_V2_OP_SET_THEME, &request, sizeof(request), &response,
      sizeof(response), NULL);

  return result == BH_DISPLAY_RESULT_OK ? (bh_display_result_t)response.result
                                        : result;
}
