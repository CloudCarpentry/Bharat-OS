/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_DISPLAY_CLIENT_H
#define BHARAT_DISPLAY_CLIENT_H

#include <stdint.h>

#include "bharat/uapi/display/display_v2.h"

/* How a program draws on the screen: it opens the display, gets a buffer that it shares
 * with the display broker, draws into it, and asks the broker to copy a part to the screen. */

typedef struct {
  bh_display_handle_t display;
  bh_display_lease_handle_t lease;
  uint32_t width;
  uint32_t height;
  uint32_t refresh_hz; /* 0: not known */
  uint32_t pixel_format;
} bh_showcase_display_session_t;

/* Only one program can have the display. */
bh_display_result_t
bh_showcase_display_open(bh_showcase_display_session_t *session);
bh_display_result_t bh_client_release_lease(bh_display_lease_handle_t lease);

/* slot: 0 to BH_CLIENT_BUFFERS - 1, one for each buffer that is open at the same time */
#define BH_CLIENT_BUFFERS 4U
bh_display_result_t bh_client_create_buffer(bh_display_lease_handle_t lease,
                                            uint32_t slot, uint32_t length,
                                            bh_gui_buffer_handle_t *out_buffer,
                                            void **out_pixels);

typedef struct {
  uint32_t x;
  uint32_t y;
  uint32_t width;
  uint32_t height;
} bh_client_region_t;

/* Copies the pixels at the start of the buffer to the region of the screen. The buffer can
 * be drawn into again when this returns. */
bh_display_result_t bh_client_present_region(bh_display_lease_handle_t lease,
                                             bh_gui_buffer_handle_t buffer,
                                             const bh_client_region_t *region,
                                             uint32_t stride_bytes);

/* One request to the broker, for the operations that have no function here. out_cap may be
 * NULL; it gets the capability that came with the answer, or 0. */
bh_display_result_t bh_display_client_call(uint32_t opcode, const void *request,
                                           uint32_t request_size, void *response,
                                           uint32_t response_size,
                                           uint32_t *out_cap);

#endif /* BHARAT_DISPLAY_CLIENT_H */
