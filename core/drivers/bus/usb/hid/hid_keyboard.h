// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_HID_KEYBOARD_H
#define BHARAT_DRIVER_USB_HID_KEYBOARD_H

/*
 * Bounded keyboard HID report decoder (boot protocol and descriptor-defined).
 * Produces normalized HID usage events only. Key layout, Unicode conversion,
 * language input and key-repeat policy belong to higher-level services.
 */

#include "hid_report.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef HID_MAX_HELD_KEYS
#define HID_MAX_HELD_KEYS 16u
#endif
#if (HID_MAX_HELD_KEYS < 6) || (HID_MAX_HELD_KEYS > 64)
#error "HID_MAX_HELD_KEYS must be in 6..64"
#endif

typedef struct {
    bool initialized;
    bool boot_mode;
    uint8_t error_usage;
    uint32_t held[HID_MAX_HELD_KEYS];
    uint8_t held_count;
} hid_keyboard_state_t;

void hid_keyboard_state_init(hid_keyboard_state_t *state);
void hid_keyboard_state_reset(hid_keyboard_state_t *state);

/* Emit key-up events for all held keys and clear state (disconnect/reset). */
hid_status_t hid_keyboard_release_all(hid_keyboard_state_t *state,
                                      hid_event_t *events, size_t capacity,
                                      size_t *out_count);

/* Decode standard USB boot-keyboard report (exactly 8 bytes). */
hid_status_t hid_keyboard_decode_boot(hid_keyboard_state_t *state,
                                      const uint8_t *report, size_t report_len,
                                      hid_event_t *events, size_t capacity,
                                      size_t *out_count);

/* Decode a descriptor-defined keyboard input report. */
hid_status_t hid_keyboard_decode_report(hid_keyboard_state_t *state,
                                        const hid_report_desc_t *desc,
                                        const uint8_t *report, size_t report_len,
                                        hid_event_t *events, size_t capacity,
                                        size_t *out_count);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_HID_KEYBOARD_H */
