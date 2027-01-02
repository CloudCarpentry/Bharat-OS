// SPDX-License-Identifier: MIT
#ifndef BHARAT_USB_CDC_ACM_TEST_FIXTURES_H
#define BHARAT_USB_CDC_ACM_TEST_FIXTURES_H

#include "usb_cdc_acm.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CDC_TEST_CONFIG_TOTAL_LENGTH 57u

/*!
 * \brief Valid CDC ACM configuration descriptor bundle.
 *
 * Layout:
 *   - Standard Configuration Descriptor (bNumInterfaces=2)
 *   - Control Interface (Class=CDC, SubClass=ACM, Protocol=none, 1 bulk-like interrupt + 0 bulk)
 *     + Functional descriptors (header, ACM, call management, union) will follow
 *   - Interrupt IN Endpoint (interface 0)
 *   - Data Interface (Class=CDC Data, SubClass=none, Protocol=none)
 *   - Bulk IN Endpoint (data in)
 *   - Bulk OUT Endpoint (data out)
 *
 * Total bytes = 48. wTotalLength = 48 (0x30).
 */
static const uint8_t k_valid_cdc_acm_cfg[] = {
    /* Configuration Descriptor */
    9, 0x02, 57, 0, 2, 1, 0, 0x80, 50, /* bLength=9,bType=2,wTotalLen=57,bNumIfaces=2,bCfgVal=1,iCfg=0,bmAttr=0x80,BMaxPwr=50 */

    /* --- Interface 0: Control (CDC ACM) --- */
    9, 0x04, /* bLength=9,bDescriptorType=4 */
    0,       /* bInterfaceNumber=0 */
    0,       /* bAlternateSetting=0 */
    1,       /* bNumEndpoints=1 */
    0x02,    /* bInterfaceClass=CDC */
    0x02,    /* bInterfaceSubClass=ACM */
    0x00,    /* bInterfaceProtocol=none */
    0,       /* iInterface=0 */

    /* Functional Descriptors (optional but included) */
    5, 0x24, 0x00, 0x10, 0x01, /* Header: bLength=5,bType=0x24, bcdCDC=1.10 LE */
    4, 0x24, 0x02, 0x02,         /* ACM: bLength=4,bType=0x24, bmCapabilities=0x02 (send break+call mgmt) */

    /* Interrupt IN Endpoint (Interface 0) */
    7, 0x05, /* bLength=7,bDescriptorType=5 */
    0x83,    /* bEndpointAddress=0x83 IN */
    0x03,    /* bmAttributes=INTR */
    0x08,    /* wMaxPacketSize low */
    0x00,    /* wMaxPacketSize high */
    10,       /* bInterval=10 */

    /* --- Interface 1: Data (CDC Data) --- */
    9, 0x04,
    1,       /* bInterfaceNumber=1 */
    0,       /* bAlternateSetting=0 */
    2,       /* bNumEndpoints=2 */
    0x0A,    /* bInterfaceClass=CDC Data */
    0x00,    /* bInterfaceSubClass=none */
    0x00,    /* bInterfaceProtocol=none */
    0,       /* iInterface=0 */

    /* Bulk IN Endpoint (Interface 1) */
    7, 0x05,
    0x81,    /* bEndpointAddress=0x81 IN */
    0x02,    /* bmAttributes=BULK */
    0x40,    /* wMaxPacketSize low */
    0x00,    /* wMaxPacketSize high */
    0,       /* bInterval=0 */

    /* Bulk OUT Endpoint (Interface 1) */
    7, 0x05,
    0x02,    /* bEndpointAddress=0x02 OUT */
    0x02,    /* bmAttributes=BULK */
    0x40,    /* wMaxPacketSize=64 LE */
    0,       /* wMaxPacketSize high */
    0        /* bInterval=0 */
};

/*!
 * \brief Composite (non-CDC) configuration descriptor.
 * Used to verify rejections.
 */
static const uint8_t k_hid_only_cfg[] = {
    9, 0x02, 25, 0, 1, 1, 0, 0x80, 50,
    9, 0x04, 0, 0, 1, 0x03, 0x01, 0x01, 0,
    7, 0x05, 0x81, 0x03, 8, 0, 10
};

/*!
 * \brief Configuration with unsupported ACM subclass (class 0x02 but subclass 0x01).
 */
static const uint8_t k_unsupported_subclass_cfg[] = {
    9, 0x02, 25, 0, 1, 1, 0, 0x80, 100,
    9, 0x04, 0, 0, 1, 0x02, 0x01, 0x00, 0,
    7, 0x05, 0x81, 0x02, 0x00, 0x02, 0
};

/*!
 * \brief Configuration with unsupported protocol.
 */
static const uint8_t k_unsupported_protocol_cfg[] = {
    9, 0x02, 25, 0, 1, 1, 0, 0x80, 100,
    9, 0x04, 0, 0, 1, 0x02, 0x02, 0x06, 0,
    7, 0x05, 0x81, 0x02, 0x00, 0x02, 0
};

/*!
 * \brief Missing bulk OUT endpoint.
 */
static const uint8_t k_missing_out_cfg[] = {
    9, 0x02, 25, 0, 1, 1, 0, 0x80, 50,
    9, 0x04, 0, 0, 1, 0x02, 0x02, 0x00, 0,
    7, 0x05, 0x81, 0x02, 0x00, 0x02, 0
};

/*!
 * \brief Non-bulk endpoint used instead of bulk.
 */
static const uint8_t k_nonbulk_ep_cfg[] = {
    9, 0x02, 32, 0, 1, 1, 0, 0x80, 100,
    9, 0x04, 0, 0, 2, 0x02, 0x02, 0x00, 0,
    7, 0x05, 0x81, 0x03, 8, 0, 10,
    7, 0x05, 0x02, 0x02, 0x00, 0x02, 0
};

/*!
 * \brief Duplicate IN endpoint (two IN endpoints).
 */
static const uint8_t k_duplicate_in_cfg[] = {
    9, 0x02, 32, 0, 1, 1, 0, 0x80, 100,
    9, 0x04, 0, 0, 2, 0x02, 0x02, 0x00, 0,
    7, 0x05, 0x81, 0x02, 0x00, 0x02, 0,
    7, 0x05, 0x82, 0x02, 0x00, 0x02, 0
};

/*!
 * \brief Alternate setting 1 (invalid per spec -- should reject alt 1).
 */
static const uint8_t k_alt_setting_cfg[] = {
    9, 0x02, 55, 0, 1, 1, 0, 0x80, 100,
    9, 0x04, 0, 1, 2, 0x02, 0x02, 0x00, 0,
    7, 0x05, 0x81, 0x02, 0x00, 0x02, 0,
    7, 0x05, 0x82, 0x02, 0x00, 0x02, 0,
    9, 0x04, 0, 1, 2, 0x02, 0x02, 0x00, 0,
    7, 0x05, 0x81, 0x02, 0x00, 0x02, 0,
    7, 0x05, 0x02, 0x02, 0x00, 0x02, 0
};

#endif /* BHARAT_USB_CDC_ACM_TEST_FIXTURES_H */
