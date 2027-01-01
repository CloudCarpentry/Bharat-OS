/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_DISPLAY_CLIENT_H
#define BHARAT_DISPLAY_CLIENT_H

#include <stdbool.h>
#include <stdint.h>

#include "bharat/uapi/display/display_v2.h"
#include <bharat/uapi/input/input_service.h>

/* How a program shows something: it opens a window, gets a buffer that it shares with the
 * display broker, draws into it, and asks the broker to copy a part to the window. A program
 * can have one window. */

typedef struct {
  uint64_t handle; /* BH_GUI_HANDLE_INVALID: not open */
  uint32_t width;
  uint32_t height;
} bh_client_window_t;

/* title: ASCII, up to 31 characters. NULL asks for the desktop, which is the whole screen
 * below all windows, and then width and height do not matter. */
bh_display_result_t bh_client_window_open(const char *title, uint32_t width,
                                          uint32_t height, bh_client_window_t *out);
bh_display_result_t bh_client_window_close(bh_client_window_t *window);

bh_display_result_t bh_client_create_buffer(const bh_client_window_t *window,
                                            uint32_t length, uint64_t *out_buffer,
                                            void **out_pixels);

typedef struct {
  uint32_t x;
  uint32_t y;
  uint32_t width;
  uint32_t height;
} bh_client_region_t;

/* Copies the pixels at the start of the buffer to the region of the window. The buffer can
 * be drawn into again when this returns. */
bh_display_result_t bh_client_present_region(const bh_client_window_t *window,
                                             uint64_t buffer,
                                             const bh_client_region_t *region,
                                             uint32_t stride_bytes);

/* Takes up to BH_INPUT_SERVICE_MAX_EVENTS events, without waiting. An event of the type
 * BH_WINDOW_EVENT is about the window. NOT_FOUND: the window has gone away. */
bh_display_result_t bh_client_window_events(const bh_client_window_t *window,
                                            bh_input_service_event_t *out_events,
                                            uint32_t max_events, uint32_t *out_count);

/* Sleeps for the time, or until the window may have events for bh_client_window_events(). Then
 * it returns true. A program that sleeps like this need not ask for events in between. */
bool bh_client_wait_for_events(uint32_t milliseconds);

/* Says if keys would write something now, so that a finger gets a keyboard on the screen */
bh_display_result_t bh_client_window_set_text_input(const bh_client_window_t *window,
                                                    bool wants_text);

/* ---- for the desktop only, other programs get PERMISSION_DENIED ---- */

typedef struct {
  uint64_t handle; /* names the window for bh_client_control_window() */
  uint32_t state;  /* BH_WINDOW_STATE_* */
  char title[32];
} bh_client_other_window_t;

/* The windows that the user can see or has minimized, without the desktop. Returns how many
 * were written to out, which has room for BH_WINDOW_PLACES. */
uint32_t bh_client_list_windows(const bh_client_window_t *desktop,
                                bh_client_other_window_t *out);
/* action: BH_WINDOW_ACTION_*. handle: from the list, or that of the desktop to activate it. */
bh_display_result_t bh_client_control_window(const bh_client_window_t *desktop,
                                             uint64_t handle, uint32_t action);
/* Shows the lowest panel_height rows of the desktop above all windows, and also the region
 * menu, which may be NULL */
bh_display_result_t bh_client_set_desktop_front(const bh_client_window_t *desktop,
                                                uint32_t panel_height,
                                                const bh_client_region_t *menu);
/* theme: BH_WINDOW_THEME_*. All windows get a BH_WINDOW_EVENT_THEME. */
bh_display_result_t bh_client_set_theme(const bh_client_window_t *desktop, uint32_t theme);

/* One request to the broker, for the operations that have no function here. out_cap may be
 * NULL; it gets the capability that came with the answer, or 0. */
bh_display_result_t bh_display_client_call(uint32_t opcode, const void *request,
                                           uint32_t request_size, void *response,
                                           uint32_t response_size,
                                           uint32_t *out_cap);

#endif /* BHARAT_DISPLAY_CLIENT_H */
