// SPDX-License-Identifier: MIT
#include "hid_bitfield.h"

hid_bit_status_t hid_bits_range_check(size_t data_len, size_t bit_offset,
                                      uint8_t width)
{
    if (data_len > (SIZE_MAX / 8u)) {
        return HID_BIT_ERR_OVERFLOW;
    }
    size_t total_bits = data_len * 8u;
    if (bit_offset > total_bits) {
        return HID_BIT_ERR_BOUNDS;
    }
    if (width == 0u || width > 32u) {
        return HID_BIT_ERR_BAD_WIDTH;
    }
    if ((size_t)width > total_bits - bit_offset) {
        return HID_BIT_ERR_BOUNDS;
    }
    return HID_BIT_OK;
}

hid_bit_status_t hid_bits_extract(const uint8_t *data, size_t data_len,
                                  size_t bit_offset, uint8_t width,
                                  uint32_t *out_value)
{
    if (!data || !out_value) {
        return HID_BIT_ERR_INVALID_ARG;
    }
    hid_bit_status_t st = hid_bits_range_check(data_len, bit_offset, width);
    if (st != HID_BIT_OK) {
        return st;
    }
    uint32_t value = 0u;
    for (uint8_t i = 0u; i < width; i++) {
        size_t bit = bit_offset + (size_t)i;
        uint8_t byte = data[bit >> 3];
        uint8_t shift = (uint8_t)(bit & 7u);
        uint8_t shifted = (uint8_t)(byte >> shift);
        uint8_t bit_value = (uint8_t)((uint32_t)shifted & 1u);
        value |= ((uint32_t)bit_value << i);
    }
    *out_value = value;
    return HID_BIT_OK;
}

hid_bit_status_t hid_bits_extract_signed(const uint8_t *data, size_t data_len,
                                         size_t bit_offset, uint8_t width,
                                         int32_t *out_value)
{
    if (!out_value) {
        return HID_BIT_ERR_INVALID_ARG;
    }
    uint32_t raw = 0u;
    hid_bit_status_t st = hid_bits_extract(data, data_len, bit_offset, width, &raw);
    if (st != HID_BIT_OK) {
        return st;
    }
    if (width < 32u) {
        uint32_t sign_bit = (uint32_t)1u << (width - 1u);
        if ((raw & sign_bit) != 0u) {
            raw |= ~(((uint32_t)1u << width) - 1u);
        }
    }
    *out_value = (int32_t)raw;
    return HID_BIT_OK;
}

hid_bit_status_t hid_bits_to_bytes(uint16_t bit_count, uint16_t *out_bytes)
{
    if (!out_bytes) {
        return HID_BIT_ERR_INVALID_ARG;
    }
    uint32_t bytes = ((uint32_t)bit_count + 7u) / 8u;
    if (bytes > 0xFFFFu) {
        return HID_BIT_ERR_OVERFLOW;
    }
    *out_bytes = (uint16_t)bytes;
    return HID_BIT_OK;
}

hid_bit_status_t hid_mul_u32_checked(uint32_t a, uint32_t b, uint32_t *out)
{
    if (!out) {
        return HID_BIT_ERR_INVALID_ARG;
    }
    if (a != 0u && b > (0xFFFFFFFFu / a)) {
        return HID_BIT_ERR_OVERFLOW;
    }
    *out = a * b;
    return HID_BIT_OK;
}

bool hid_report_length_valid(size_t actual, uint16_t required_bytes)
{
    return actual == (size_t)required_bytes;
}
