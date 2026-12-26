// SPDX-License-Identifier: MIT
#include "usb_descriptor.h"

/*
 * USB string descriptor handling (USB 2.0 section 9.6.7).
 *
 * Layout: bLength, bDescriptorType (0x03), then bLength - 2 bytes of
 * UTF-16LE code units. String index 0 (language ID descriptor) carries a
 * list of 16-bit LANGIDs instead of text.
 */

static uint16_t utf16_unit(const uint8_t *payload, size_t index)
{
    return bh_usb_desc_read_le16(payload + (index * 2u));
}

static bool is_high_surrogate(uint16_t unit)
{
    return unit >= 0xD800u && unit <= 0xDBFFu;
}

static bool is_low_surrogate(uint16_t unit)
{
    return unit >= 0xDC00u && unit <= 0xDFFFu;
}

/*
 * Validate a string descriptor frame and its UTF-16LE payload.
 * On success returns the number of code units through `out_units`.
 */
static bh_usb_desc_status_t validate_string(const uint8_t *buf, size_t len,
                                            size_t *out_units)
{
    uint8_t bLength;
    size_t units;
    size_t i;

    if (buf == NULL) {
        return BH_USB_DESC_ERR_INVALID_ARGUMENT;
    }
    if (len < BH_USB_DESC_HEADER_SIZE) {
        return BH_USB_DESC_ERR_TRUNCATED;
    }
    bLength = buf[0];
    if (bLength == 0u) {
        return BH_USB_DESC_ERR_ZERO_LENGTH;
    }
    if (bLength < BH_USB_DESC_HEADER_SIZE) {
        return BH_USB_DESC_ERR_INVALID_LENGTH;
    }
    if ((size_t)bLength > len) {
        return BH_USB_DESC_ERR_TRUNCATED;
    }
    if (bLength > BH_USB_DESC_MAX_STRING_BYTES) {
        return BH_USB_DESC_ERR_LIMIT_EXCEEDED;
    }
    if (buf[1] != BH_USB_DESC_TYPE_STRING) {
        return BH_USB_DESC_ERR_INVALID_TYPE;
    }
    /* bLength must be 2 + 2 * N for UTF-16LE code units. */
    if ((bLength & 1u) != 0u) {
        return BH_USB_DESC_ERR_INVALID_STRING;
    }
    units = ((size_t)bLength - BH_USB_DESC_HEADER_SIZE) / 2u;
    if (units > BH_USB_DESC_MAX_STRING_UNITS) {
        return BH_USB_DESC_ERR_LIMIT_EXCEEDED;
    }

    for (i = 0u; i < units; i++) {
        uint16_t unit = utf16_unit(buf + BH_USB_DESC_HEADER_SIZE, i);

        if (unit == 0x0000u) {
            /* Embedded NUL is not usable in a C string. Reject explicitly. */
            return BH_USB_DESC_ERR_INVALID_STRING;
        }
        if (is_high_surrogate(unit)) {
            uint16_t low;
            if ((i + 1u) >= units) {
                return BH_USB_DESC_ERR_INVALID_STRING;
            }
            low = utf16_unit(buf + BH_USB_DESC_HEADER_SIZE, i + 1u);
            if (!is_low_surrogate(low)) {
                return BH_USB_DESC_ERR_INVALID_STRING;
            }
            i++; /* consume the low surrogate */
        } else if (is_low_surrogate(unit)) {
            return BH_USB_DESC_ERR_INVALID_STRING;
        }
    }

    if (out_units != NULL) {
        *out_units = units;
    }
    return BH_USB_DESC_OK;
}

bh_usb_desc_status_t bh_usb_parse_string_desc(const uint8_t *buf, size_t len,
                                              bh_usb_string_desc_t *out)
{
    bh_usb_desc_status_t status;
    size_t units = 0u;

    if (out == NULL) {
        return BH_USB_DESC_ERR_INVALID_ARGUMENT;
    }
    status = validate_string(buf, len, &units);
    if (status != BH_USB_DESC_OK) {
        return status;
    }
    out->bLength = buf[0];
    out->bDescriptorType = buf[1];
    out->utf16le = buf + BH_USB_DESC_HEADER_SIZE;
    out->utf16_units = units;
    return BH_USB_DESC_OK;
}

bh_usb_desc_status_t bh_usb_string_validate(const uint8_t *buf, size_t len,
                                            size_t *out_utf16_units)
{
    size_t units = 0u;
    bh_usb_desc_status_t status = validate_string(buf, len, &units);

    if (status == BH_USB_DESC_OK && out_utf16_units != NULL) {
        *out_utf16_units = units;
    }
    return status;
}

static size_t utf8_length_for_codepoint(uint32_t cp)
{
    if (cp <= 0x7Fu) {
        return 1u;
    }
    if (cp <= 0x7FFu) {
        return 2u;
    }
    if (cp <= 0xFFFFu) {
        return 3u;
    }
    return 4u;
}

static void utf8_write(uint8_t *p, uint32_t cp, size_t n)
{
    if (n == 1u) {
        p[0] = (uint8_t)cp;
    } else if (n == 2u) {
        p[0] = (uint8_t)(0xC0u | (cp >> 6));
        p[1] = (uint8_t)(0x80u | (cp & 0x3Fu));
    } else if (n == 3u) {
        p[0] = (uint8_t)(0xE0u | (cp >> 12));
        p[1] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
        p[2] = (uint8_t)(0x80u | (cp & 0x3Fu));
    } else {
        p[0] = (uint8_t)(0xF0u | (cp >> 18));
        p[1] = (uint8_t)(0x80u | ((cp >> 12) & 0x3Fu));
        p[2] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
        p[3] = (uint8_t)(0x80u | (cp & 0x3Fu));
    }
}

bh_usb_desc_status_t bh_usb_string_decode_utf8(const uint8_t *buf, size_t len, char *out,
                                               size_t out_capacity, size_t *out_len)
{
    bh_usb_desc_status_t status;
    size_t units = 0u;
    size_t needed = 0u;
    size_t i;
    size_t pos = 0u;

    if (out == NULL) {
        return BH_USB_DESC_ERR_INVALID_ARGUMENT;
    }
    status = validate_string(buf, len, &units);
    if (status != BH_USB_DESC_OK) {
        return status;
    }

    /* First pass: compute exact UTF-8 size including the NUL terminator. */
    for (i = 0u; i < units; i++) {
        uint16_t unit = utf16_unit(buf + BH_USB_DESC_HEADER_SIZE, i);
        uint32_t cp;

        if (is_high_surrogate(unit)) {
            uint16_t low = utf16_unit(buf + BH_USB_DESC_HEADER_SIZE, i + 1u);
            cp = 0x10000u + (((uint32_t)unit - 0xD800u) << 10) +
                 ((uint32_t)low - 0xDC00u);
            i++;
        } else {
            cp = (uint32_t)unit;
        }
        needed += utf8_length_for_codepoint(cp);
    }
    if (needed + 1u > out_capacity) {
        return BH_USB_DESC_ERR_NO_SPACE;
    }

    /* Second pass: encode. Validation above guarantees well-formed pairs. */
    for (i = 0u; i < units; i++) {
        uint16_t unit = utf16_unit(buf + BH_USB_DESC_HEADER_SIZE, i);
        uint32_t cp;
        size_t n;

        if (is_high_surrogate(unit)) {
            uint16_t low = utf16_unit(buf + BH_USB_DESC_HEADER_SIZE, i + 1u);
            cp = 0x10000u + (((uint32_t)unit - 0xD800u) << 10) +
                 ((uint32_t)low - 0xDC00u);
            i++;
        } else {
            cp = (uint32_t)unit;
        }
        n = utf8_length_for_codepoint(cp);
        utf8_write((uint8_t *)out + pos, cp, n);
        pos += n;
    }
    out[pos] = '\0';
    if (out_len != NULL) {
        *out_len = pos;
    }
    return BH_USB_DESC_OK;
}

bh_usb_desc_status_t bh_usb_string_parse_langids(const uint8_t *buf, size_t len,
                                                 uint16_t *out_ids, size_t out_capacity,
                                                 size_t *out_count)
{
    bh_usb_desc_status_t status;
    size_t units = 0u;
    size_t i;

    if (out_count == NULL) {
        return BH_USB_DESC_ERR_INVALID_ARGUMENT;
    }
    if (out_ids == NULL && out_capacity != 0u) {
        return BH_USB_DESC_ERR_INVALID_ARGUMENT;
    }
    status = validate_string(buf, len, &units);
    if (status != BH_USB_DESC_OK) {
        return status;
    }
    /* Language ID descriptor must carry at least one LANGID. */
    if (units == 0u) {
        return BH_USB_DESC_ERR_INVALID_STRING;
    }
    for (i = 0u; i < units; i++) {
        uint16_t langid = utf16_unit(buf + BH_USB_DESC_HEADER_SIZE, i);
        if (langid == 0x0000u) {
            return BH_USB_DESC_ERR_INVALID_STRING;
        }
    }

    *out_count = units;
    if (out_capacity < units) {
        return BH_USB_DESC_ERR_NO_SPACE;
    }
    for (i = 0u; i < units; i++) {
        out_ids[i] = utf16_unit(buf + BH_USB_DESC_HEADER_SIZE, i);
    }
    return BH_USB_DESC_OK;
}
