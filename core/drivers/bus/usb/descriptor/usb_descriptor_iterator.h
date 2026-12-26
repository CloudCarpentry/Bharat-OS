// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_DESCRIPTOR_ITERATOR_H
#define BHARAT_DRIVER_USB_DESCRIPTOR_ITERATOR_H

/*
 * Bounded descriptor iterator and configuration bundle validator.
 *
 * The iterator walks a caller-owned byte buffer, one descriptor at a time.
 * It never allocates memory, never reads past `length`, and rejects
 * zero-length or malformed descriptors before advancing. State lives only
 * in bh_usb_descriptor_iter_t, so multiple iterators can be interleaved.
 */

#include "usb_descriptor.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const uint8_t *buffer;
    size_t length;
    size_t offset;
    uint8_t count;
} bh_usb_descriptor_iter_t;

/*
 * Initialize an iterator over `buf[0..len)`.
 * `buf` must be non-NULL; `len` may be zero (the first next call returns END).
 */
bh_usb_desc_status_t bh_usb_descriptor_iter_init(bh_usb_descriptor_iter_t *iter,
                                                 const uint8_t *buf, size_t len);

/*
 * Return the next descriptor view.
 *   BH_USB_DESC_OK    descriptor returned in `out`
 *   BH_USB_DESC_END   no bytes remain
 *   negative status   zero-length, invalid length, truncated descriptor or
 *                     descriptor count limit exceeded
 *
 * `iter->offset` advances only after a descriptor is validated. A malformed
 * descriptor leaves the offset unchanged, so repeated calls return the same
 * error and never loop forever.
 */
bh_usb_desc_status_t bh_usb_descriptor_iter_next(bh_usb_descriptor_iter_t *iter,
                                                 bh_usb_descriptor_view_t *out);

/*
 * Validate a complete configuration bundle (configuration descriptor followed
 * by its interface, alternate-setting, endpoint, IAD and class-specific
 * descriptors). The buffer must contain at least wTotalLength bytes; bytes
 * after wTotalLength are ignored.
 *
 * Checks include:
 *   - wTotalLength bounds and truncation
 *   - descriptor framing and descriptor count limit
 *   - unique (interface number, alternate setting) pairs
 *   - every interface 0..bNumInterfaces-1 present with alternate setting 0
 *   - endpoint descriptors only after an interface descriptor
 *   - declared bNumEndpoints equals the actual endpoint count per setting
 *   - no duplicate endpoint address within one interface alternate setting
 *   - IAD interface ranges within bNumInterfaces
 *   - class-specific, vendor-specific and unknown descriptors skipped safely
 *
 * On success, `out` (optional) receives the bounded summary.
 * On failure, `*out` is not modified.
 */
bh_usb_desc_status_t bh_usb_validate_configuration(const uint8_t *buf, size_t len,
                                                   bh_usb_config_summary_t *out);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_DESCRIPTOR_ITERATOR_H */
