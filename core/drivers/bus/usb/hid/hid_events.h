// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_HID_EVENTS_H
#define BHARAT_DRIVER_USB_HID_EVENTS_H

/*
 * Minimal transport-neutral normalized HID input events.
 *
 * These events are internal to the portable HID library. They do not modify
 * or depend on Bharat-OS inputmgr, GUI or privilege contracts.
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    HID_EVENT_NONE = 0,
    HID_EVENT_KEY_DOWN,
    HID_EVENT_KEY_UP,
    HID_EVENT_BUTTON_DOWN,
    HID_EVENT_BUTTON_UP,
    HID_EVENT_REL_MOTION,
    HID_EVENT_ABS_AXIS,
    HID_EVENT_WHEEL,
    HID_EVENT_CONSUMER
} hid_event_type_t;

typedef struct {
    hid_event_type_t type;
    uint16_t usage_page;
    uint16_t usage;
    int32_t value;
    uint8_t report_id;
} hid_event_t;

/* Return a static string for diagnostics. */
const char *hid_event_type_string(hid_event_type_t type);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_HID_EVENTS_H */
