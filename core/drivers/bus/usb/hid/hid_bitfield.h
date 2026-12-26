// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_HID_BITFIELD_H
#define BHARAT_DRIVER_USB_HID_BITFIELD_H

/*
 * Reusable HID report bitfield helpers.
 *
 * HID reports are little-endian at the bit level: bit 0 is the least
 * significant bit of byte 0, and fields may start at any bit offset.
 * All helpers bounds-check and avoid unaligned accesses.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    HID_BIT_OK = 0,
    HID_BIT_ERR_INVALID_ARG = -1,
    HID_BIT_ERR_BAD_WIDTH = -2,
    HID_BIT_ERR_BOUNDS = -3,
    HID_BIT_ERR_OVERFLOW = -4
} hid_bit_status_t;

/* Extract 1..32 unsigned bits starting at bit_offset. */
hid_bit_status_t hid_bits_extract(const uint8_t *data, size_t data_len,
                                  size_t bit_offset, uint8_t width,
                                  uint32_t *out_value);

/* Extract 1..32 bits and sign-extend from width. */
hid_bit_status_t hid_bits_extract_signed(const uint8_t *data, size_t data_len,
                                         size_t bit_offset, uint8_t width,
                                         int32_t *out_value);

/* Overflow-safe bit offset + width check. */
hid_bit_status_t hid_bits_range_check(size_t data_len, size_t bit_offset,
                                      uint8_t width);

/* Convert bit count to required bytes (overflow-safe). */
hid_bit_status_t hid_bits_to_bytes(uint16_t bit_count, uint16_t *out_bytes);

/* Overflow-safe multiplication for report size/count checks. */
hid_bit_status_t hid_mul_u32_checked(uint32_t a, uint32_t b, uint32_t *out);

/* Validate that a report buffer has exactly the required byte length. */
bool hid_report_length_valid(size_t actual, uint16_t required_bytes);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_HID_BITFIELD_H */
