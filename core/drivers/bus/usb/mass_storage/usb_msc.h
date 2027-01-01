// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_MSC_H
#define BHARAT_DRIVER_USB_MSC_H

/*
 * Shared contracts for the portable USB Mass Storage Class (MSC)
 * foundation: Bulk-Only Transport (BOT) and SCSI transparent command set.
 *
 * Specifications baseline:
 *   - USB Mass Storage Class Bulk-Only Transport, revision 1.0
 *     (CBW 31 bytes, CSW 13 bytes, class requests 0xFE/0xFF).
 *   - USB Mass Storage Class Specification Overview 1.4
 *     (class 0x08, subclass 0x06 SCSI transparent, protocol 0x50 BOT).
 *   - SCSI Primary Commands (SPC) and SCSI Block Commands (SBC)
 *     for the small supported command subset.
 *
 * Design rules:
 *   - Freestanding C11, no heap allocation, no global mutable state.
 *   - Untrusted wire bytes are decoded explicitly; no packed C struct cast.
 *   - No hardware register access, scheduler or timer dependency.
 *   - All buffers and state objects are caller-owned and bounded.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* USB class triple for SCSI transparent command set over Bulk-Only Transport. */
#define BH_USB_MSC_CLASS_MASS_STORAGE 0x08u
#define BH_USB_MSC_SUBCLASS_SCSI 0x06u
#define BH_USB_MSC_PROTOCOL_BOT 0x50u

/* Class-specific interface requests (BOT 1.0 section 3.1/3.2). */
#define BH_USB_MSC_REQ_GET_MAX_LUN 0xFEu
#define BH_USB_MSC_REQ_RESET 0xFFu
#define BH_USB_MSC_REQ_TYPE_GET_MAX_LUN 0xA1u /* IN | CLASS | INTERFACE */

/* BOT maximum logical unit number: GET_MAX_LUN returns values 0..15. */
#define BH_USB_MSC_MAX_LUN 15u
#define BH_USB_MSC_DEFAULT_MAX_LUN 0u

/* Explicit compile-time resource limits. */
#ifndef BH_USB_MSC_MAX_TRANSFER_BYTES
#define BH_USB_MSC_MAX_TRANSFER_BYTES 65536u
#endif
#ifndef BH_USB_MSC_MAX_RESET_RECOVERIES
#define BH_USB_MSC_MAX_RESET_RECOVERIES 1u
#endif

typedef enum {
    BH_USB_MSC_STATUS_OK = 0,
    /* Asynchronous operation accepted; completion arrives later. */
    BH_USB_MSC_STATUS_IN_PROGRESS = 1,

    BH_USB_MSC_ERR_INVALID_ARG = -1,
    BH_USB_MSC_ERR_DESCRIPTOR = -2,
    BH_USB_MSC_ERR_NO_INTERFACE = -3,
    BH_USB_MSC_ERR_UNSUPPORTED_CLASS = -4,
    BH_USB_MSC_ERR_UNSUPPORTED_SUBCLASS = -5,
    BH_USB_MSC_ERR_UNSUPPORTED_TRANSPORT = -6,
    BH_USB_MSC_ERR_INVALID_ALT_SETTING = -7,
    BH_USB_MSC_ERR_INVALID_ENDPOINT = -8,
    BH_USB_MSC_ERR_LUN_OUT_OF_RANGE = -9,
    BH_USB_MSC_ERR_NO_SPACE = -10,
    BH_USB_MSC_ERR_OVERFLOW = -11,
    BH_USB_MSC_ERR_BAD_STATE = -12,
    BH_USB_MSC_ERR_PROTOCOL = -13,
    BH_USB_MSC_ERR_BAD_SIGNATURE = -14,
    BH_USB_MSC_ERR_BAD_TAG = -15,
    BH_USB_MSC_ERR_BAD_RESIDUE = -16,
    BH_USB_MSC_ERR_FAILED = -17,
    BH_USB_MSC_ERR_PHASE_ERROR = -18,
    BH_USB_MSC_ERR_INCOMPLETE = -19,
    BH_USB_MSC_ERR_TIMEOUT = -20,
    BH_USB_MSC_ERR_CANCELLED = -21,
    BH_USB_MSC_ERR_STALLED = -22,
    BH_USB_MSC_ERR_DISCONNECTED = -23,
    BH_USB_MSC_ERR_RESET = -24,
    BH_USB_MSC_ERR_IO = -25,
    BH_USB_MSC_ERR_NO_DEVICE = -26,
    BH_USB_MSC_ERR_STALE = -27,
    BH_USB_MSC_ERR_UNSUPPORTED = -28,
    BH_USB_MSC_ERR_CHECK_CONDITION = -29,
    BH_USB_MSC_ERR_MEDIUM_NOT_PRESENT = -30,
    BH_USB_MSC_ERR_NOT_READY = -31,
    BH_USB_MSC_ERR_UNIT_ATTENTION = -32,
    BH_USB_MSC_ERR_WRITE_PROTECTED = -33,
    BH_USB_MSC_ERR_RANGE = -34,
    BH_USB_MSC_ERR_WRITE_DISABLED = -35
} bh_usb_msc_status_t;

const char *bh_usb_msc_status_string(bh_usb_msc_status_t status);

/* Explicit little-endian wire helpers (safe for unaligned buffers). */
static inline uint16_t bh_usb_msc_read_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8));
}

static inline uint32_t bh_usb_msc_read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void bh_usb_msc_write_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static inline void bh_usb_msc_write_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static inline void bh_usb_msc_write_be16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)((v >> 8) & 0xFFu);
    p[1] = (uint8_t)(v & 0xFFu);
}

static inline void bh_usb_msc_write_be24(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)((v >> 16) & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)(v & 0xFFu);
}

static inline void bh_usb_msc_write_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)((v >> 24) & 0xFFu);
    p[1] = (uint8_t)((v >> 16) & 0xFFu);
    p[2] = (uint8_t)((v >> 8) & 0xFFu);
    p[3] = (uint8_t)(v & 0xFFu);
}

static inline uint16_t bh_usb_msc_read_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static inline uint32_t bh_usb_msc_read_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static inline uint64_t bh_usb_msc_read_be64(const uint8_t *p)
{
    return ((uint64_t)bh_usb_msc_read_be32(p) << 32) |
           (uint64_t)bh_usb_msc_read_be32(p + 4);
}

static inline void bh_usb_msc_write_be64(uint8_t *p, uint64_t v)
{
    bh_usb_msc_write_be32(p, (uint32_t)(v >> 32));
    bh_usb_msc_write_be32(p + 4, (uint32_t)(v & 0xFFFFFFFFu));
}

/* BOT wire constants. */
#define BH_USB_MSC_CBW_SIZE 31u
#define BH_USB_MSC_CSW_SIZE 13u
#define BH_USB_MSC_MAX_CDB_LENGTH 16u
#define BH_USB_MSC_CBW_SIGNATURE 0x43425355u /* "USBC" little-endian */
#define BH_USB_MSC_CSW_SIGNATURE 0x53425355u /* "USBS" little-endian */
#define BH_USB_MSC_CBW_FLAG_IN 0x80u
#define BH_USB_MSC_CBW_FLAG_MASK 0x80u
#define BH_USB_MSC_CBW_LUN_MASK 0x0Fu
#define BH_USB_MSC_CBW_CBLEN_MASK 0x1Fu
#define BH_USB_MSC_CSW_STATUS_PASSED 0x00u
#define BH_USB_MSC_CSW_STATUS_FAILED 0x01u
#define BH_USB_MSC_CSW_STATUS_PHASE_ERROR 0x02u

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_MSC_H */
