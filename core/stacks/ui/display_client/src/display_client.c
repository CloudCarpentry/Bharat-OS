/* SPDX-License-Identifier: MIT */
#include "bharat_display_client.h"

#include <stddef.h>
#include <string.h>

#include "bharat/uapi/display/bharat_display_broker_v2_types.h"
#include "bharat/uapi/display/lease.h"
#include <bharat/ipc/ipc.h>
#include <bharat/namesvc/client.h>
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/init/bootstrap.h>
#include <bharat/uapi/system/memory.h>
#include <bharat/vm/memory.h>

#define DISPLAY_SERVICE_NAME "display_broker"
#define DISPLAY_SERVICE_ID UINT32_C(23)
#define DISPLAY_INTERFACE_VERSION UINT32_C(2)

/* A place in the program that nothing else uses */
#define BUFFER_ADDRESS UINT64_C(0x70000000)

static bharat_ipc_endpoint_t g_display_endpoint = BHARAT_CAP_INVALID_HANDLE;

bh_display_result_t bh_display_client_call(uint32_t opcode, const void *request,
                                           uint32_t request_size, void *response,
                                           uint32_t response_size,
                                           uint32_t *out_cap) {
  const bharat_ipc_msg_header_t request_header = {
      .header_version = BHARAT_IPC_HEADER_VERSION_V1,
      .service_id = DISPLAY_SERVICE_ID,
      .interface_version = DISPLAY_INTERFACE_VERSION,
      .opcode = opcode,
      .payload_size = request_size,
  };
  bharat_ipc_msg_header_t response_header = {0};

  if (out_cap != NULL) {
    *out_cap = 0;
  }
  if (g_display_endpoint == BHARAT_CAP_INVALID_HANDLE ||
      bharat_ipc_call(g_display_endpoint, &request_header, request,
                      &response_header, response, response_size) != 0) {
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

bh_display_result_t
bh_showcase_display_open(bh_showcase_display_session_t *session) {
  bharat_display_broker_v2_EnumerateDisplaysReq_t enumerate_request = {0};
  bharat_display_broker_v2_EnumerateDisplaysResp_t enumerate_response = {0};
  bharat_display_broker_v2_QueryDisplayModeReq_t mode_request = {0};
  bharat_display_broker_v2_QueryDisplayModeResp_t mode_response = {0};
  bharat_display_broker_v2_RequestDisplayLeaseReq_t lease_request = {0};
  bharat_display_broker_v2_RequestDisplayLeaseResp_t lease_response = {0};
  bh_display_result_t result;

  if (session == NULL) {
    return BH_DISPLAY_RESULT_INVALID_ARGUMENT;
  }
  memset(session, 0, sizeof(*session));

  result = connect_display_broker();
  if (result != BH_DISPLAY_RESULT_OK) {
    return result;
  }
  result = bh_display_client_call(BH_DISPLAY_BROKER_V2_OP_ENUMERATE_DISPLAYS,
                        &enumerate_request, sizeof(enumerate_request),
                        &enumerate_response, sizeof(enumerate_response), NULL);
  if (result != BH_DISPLAY_RESULT_OK) {
    return result;
  }
  if (enumerate_response.result != BH_DISPLAY_RESULT_OK ||
      enumerate_response.display_count == 0 ||
      !bh_gui_handle_validate(enumerate_response.display_handle_0,
                              BH_GUI_RESOURCE_DISPLAY)) {
    return enumerate_response.result == BH_DISPLAY_RESULT_OK
               ? BH_DISPLAY_RESULT_NOT_FOUND
               : (bh_display_result_t)enumerate_response.result;
  }

  mode_request.display_handle = enumerate_response.display_handle_0;
  result =
      bh_display_client_call(BH_DISPLAY_BROKER_V2_OP_QUERY_DISPLAY_MODE, &mode_request,
                   sizeof(mode_request), &mode_response, sizeof(mode_response), NULL);
  if (result != BH_DISPLAY_RESULT_OK) {
    return result;
  }
  if (mode_response.result != BH_DISPLAY_RESULT_OK ||
      mode_response.width == 0 || mode_response.height == 0 ||
      mode_response.pixel_format != BH_DISPLAY_FORMAT_XRGB8888) {
    return mode_response.result == BH_DISPLAY_RESULT_OK
               ? BH_DISPLAY_RESULT_FORMAT_UNSUPPORTED
               : (bh_display_result_t)mode_response.result;
  }

  lease_request.display_handle = enumerate_response.display_handle_0;
  lease_request.requested_rights = BHARAT_DISPLAY_RIGHT_LEASE |
                                   BHARAT_DISPLAY_RIGHT_WRITE |
                                   BHARAT_DISPLAY_RIGHT_PRESENT;
  result = bh_display_client_call(BH_DISPLAY_BROKER_V2_OP_REQUEST_DISPLAY_LEASE,
                        &lease_request, sizeof(lease_request), &lease_response,
                        sizeof(lease_response), NULL);
  if (result != BH_DISPLAY_RESULT_OK) {
    return result;
  }
  if (lease_response.result != BH_DISPLAY_RESULT_OK ||
      !bh_gui_handle_validate(lease_response.lease_handle,
                              BH_GUI_RESOURCE_LEASE) ||
      (lease_response.granted_rights & lease_request.requested_rights) !=
          lease_request.requested_rights) {
    return lease_response.result == BH_DISPLAY_RESULT_OK
               ? BH_DISPLAY_RESULT_PERMISSION_DENIED
               : (bh_display_result_t)lease_response.result;
  }

  session->display = enumerate_response.display_handle_0;
  session->lease = lease_response.lease_handle;
  session->width = mode_response.width;
  session->height = mode_response.height;
  session->refresh_hz = mode_response.refresh_hz;
  session->pixel_format = mode_response.pixel_format;
  return BH_DISPLAY_RESULT_OK;
}

bh_display_result_t bh_client_release_lease(bh_display_lease_handle_t lease) {
  const bharat_display_broker_v2_ReleaseDisplayLeaseReq_t request = {
      .lease_handle = lease,
  };
  bharat_display_broker_v2_ReleaseDisplayLeaseResp_t response = {0};
  bh_display_result_t result;

  if (lease == BH_GUI_HANDLE_INVALID) {
    return BH_DISPLAY_RESULT_OK;
  }
  result = bh_display_client_call(BH_DISPLAY_BROKER_V2_OP_RELEASE_DISPLAY_LEASE,
                                  &request, sizeof(request), &response,
                                  sizeof(response), NULL);
  return result == BH_DISPLAY_RESULT_OK ? (bh_display_result_t)response.result
                                        : result;
}

bh_display_result_t bh_client_create_buffer(bh_display_lease_handle_t lease,
                                            uint32_t slot, uint32_t length,
                                            bh_gui_buffer_handle_t *out_buffer,
                                            void **out_pixels) {
  const bharat_display_broker_v2_CreateBufferReq_t request = {
      .lease_handle = lease,
      .length = length,
  };
  bharat_display_broker_v2_CreateBufferResp_t response = {0};
  const bharat_user_startup_t *startup = bharat_runtime_get_startup();
  uint32_t memory_cap = 0;
  bh_display_result_t result;

  if (startup == NULL || slot >= BH_CLIENT_BUFFERS || out_buffer == NULL ||
      out_pixels == NULL) {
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
                    BUFFER_ADDRESS + (uint64_t)slot * BH_MEMORY_MAX_LENGTH,
                    ((uint64_t)length + 4095U) & ~UINT64_C(4095),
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

bh_display_result_t bh_client_present_region(bh_display_lease_handle_t lease,
                                             bh_gui_buffer_handle_t buffer,
                                             const bh_client_region_t *region,
                                             uint32_t stride_bytes) {
  const bharat_display_broker_v2_PresentRegionReq_t request = {
      .lease_handle = lease,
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
