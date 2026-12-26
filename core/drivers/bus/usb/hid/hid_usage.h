// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_HID_USAGE_H
#define BHARAT_DRIVER_USB_HID_USAGE_H

/*
 * Portable HID usage code definitions.
 *
 * Baseline: USB HID Specification 1.11 (https://www.usb.org/sites/default/files/hid1_11.pdf)
 * and the official HID Usage Tables (Generic Desktop, Keyboard/Keypad,
 * LED, Button, Consumer). Only the subset needed by the bounded parser and
 * decoders is defined here; unknown usages are preserved as raw 32-bit values
 * where the API allows it.
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Usage pages (HID Usage Tables, section 3). */
#define HID_USAGE_PAGE_UNDEFINED       0x0000u
#define HID_USAGE_PAGE_GENERIC_DESKTOP 0x0001u
#define HID_USAGE_PAGE_KEYBOARD        0x0007u
#define HID_USAGE_PAGE_LED             0x0008u
#define HID_USAGE_PAGE_BUTTON          0x0009u
#define HID_USAGE_PAGE_CONSUMER        0x000Cu

/* Generic Desktop usages. */
#define HID_USAGE_GD_POINTER           0x0001u
#define HID_USAGE_GD_MOUSE             0x0002u
#define HID_USAGE_GD_JOYSTICK          0x0004u
#define HID_USAGE_GD_GAMEPAD           0x0005u
#define HID_USAGE_GD_KEYBOARD          0x0006u
#define HID_USAGE_GD_KEYPAD            0x0007u
#define HID_USAGE_GD_MULTI_AXIS        0x0008u
#define HID_USAGE_GD_X                 0x0030u
#define HID_USAGE_GD_Y                 0x0031u
#define HID_USAGE_GD_Z                 0x0032u
#define HID_USAGE_GD_RX                0x0033u
#define HID_USAGE_GD_RY                0x0034u
#define HID_USAGE_GD_RZ                0x0035u
#define HID_USAGE_GD_SLIDER            0x0036u
#define HID_USAGE_GD_DIAL              0x0037u
#define HID_USAGE_GD_WHEEL             0x0038u
#define HID_USAGE_GD_HAT_SWITCH        0x0039u

/* Keyboard/Keypad usages (subset). */
#define HID_USAGE_KEY_ERROR_ROLLOVER   0x0001u
#define HID_USAGE_KEY_POST_FAIL        0x0002u
#define HID_USAGE_KEY_ERROR_UNDEFINED  0x0003u
#define HID_USAGE_KEY_A                0x0004u
#define HID_USAGE_KEY_B                0x0005u
#define HID_USAGE_KEY_C                0x0006u
#define HID_USAGE_KEY_Z                0x001Du
#define HID_USAGE_KEY_1                0x001Eu
#define HID_USAGE_KEY_0                0x0027u
#define HID_USAGE_KEY_ENTER            0x0028u
#define HID_USAGE_KEY_ESCAPE           0x0029u
#define HID_USAGE_KEY_BACKSPACE        0x002Au
#define HID_USAGE_KEY_TAB              0x002Bu
#define HID_USAGE_KEY_SPACE            0x002Cu
#define HID_USAGE_KEY_CAPS_LOCK        0x0039u
#define HID_USAGE_KEY_LEFT_CTRL        0x00E0u
#define HID_USAGE_KEY_LEFT_SHIFT       0x00E1u
#define HID_USAGE_KEY_LEFT_ALT        0x00E2u
#define HID_USAGE_KEY_LEFT_GUI        0x00E3u
#define HID_USAGE_KEY_RIGHT_CTRL       0x00E4u
#define HID_USAGE_KEY_RIGHT_SHIFT      0x00E5u
#define HID_USAGE_KEY_RIGHT_ALT       0x00E6u
#define HID_USAGE_KEY_RIGHT_GUI       0x00E7u
#define HID_USAGE_KEY_MAX              0x00FFu

/* LED usages. */
#define HID_USAGE_LED_NUM_LOCK         0x0001u
#define HID_USAGE_LED_CAPS_LOCK        0x0002u
#define HID_USAGE_LED_SCROLL_LOCK      0x0003u
#define HID_USAGE_LED_COMPOSE          0x0004u
#define HID_USAGE_LED_KANA             0x0005u

/* Button usages are 1..N on the Button page. */
#define HID_USAGE_BUTTON_1             0x0001u

/* Consumer control usages (subset). */
#define HID_USAGE_CONSUMER_POWER       0x0030u
#define HID_USAGE_CONSUMER_MUTE        0x00E2u
#define HID_USAGE_CONSUMER_VOL_UP      0x00E9u
#define HID_USAGE_CONSUMER_VOL_DOWN    0x00EAu
#define HID_USAGE_CONSUMER_PLAY_PAUSE  0x00CDu
#define HID_USAGE_CONSUMER_NEXT_TRACK  0x00B5u
#define HID_USAGE_CONSUMER_PREV_TRACK  0x00B6u

static inline uint32_t hid_usage_make(uint16_t page, uint16_t usage)
{
    return ((uint32_t)page << 16) | (uint32_t)usage;
}

static inline uint16_t hid_usage_page(uint32_t full_usage)
{
    return (uint16_t)((full_usage >> 16) & 0xFFFFu);
}

static inline uint16_t hid_usage_id(uint32_t full_usage)
{
    return (uint16_t)(full_usage & 0xFFFFu);
}

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_HID_USAGE_H */
