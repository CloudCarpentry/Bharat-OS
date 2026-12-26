// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_HID_MOUSE_H
#define BHARAT_DRIVER_USB_HID_MOUSE_H

/*
 * Bounded mouse HID report decoder.
 * Boot protocol (fixed 3-byte report) and descriptor-defined report protocol
 * (relative X/Y, wheel, buttons, report IDs) are distinguished by API.
 */

#include "hid_report.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HID_MOUSE_MAX_BUTTONS 32u

typedef struct {
    bool initialized;
    bool boot_mode;
    uint32_t button_mask;
} hid_mouse_state_t;

void hid_mouse_state_init(hid_mouse_state_t *state);
void hid_mouse_state_reset(hid_mouse_state_t *state);

/* Emit button-up events for held buttons and clear state. */
hid_status_t hid_mouse_release_all(hid_mouse_state_t *state,
                                   hid_event_t *events, size_t capacity,
                                   size_t *out_count);

/* Decode standard USB boot-mouse report (exactly 3 bytes, 3 buttons). */
hid_status_t hid_mouse_decode_boot(hid_mouse_state_t *state,
                                   const uint8_t *report, size_t report_len,
                                   hid_event_t *events, size_t capacity,
                                   size_t *out_count);

/* Decode a descriptor-defined mouse input report. */
hid_status_t hid_mouse_decode_report(hid_mouse_state_t *state,
                                     const hid_report_desc_t *desc,
                                     const uint8_t *report, size_t report_len,
                                     hid_event_t *events, size_t capacity,
                                     size_t *out_count);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_HID_MOUSE_H */
