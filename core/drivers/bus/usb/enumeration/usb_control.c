// SPDX-License-Identifier: MIT
#include "usb_control.h"
#include "usb_address_pool.h"

static void write_le16(uint8_t out[2], uint16_t v)
{
    out[0] = (uint8_t)(v & 0xFFu);
    out[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static uint16_t read_le16(const uint8_t in[2])
{
    return (uint16_t)((uint16_t)in[0] | (uint16_t)((uint16_t)in[1] << 8));
}

static bool valid_ep0_mps(uint8_t mps)
{
    return mps == 8u || mps == 16u || mps == 32u || mps == 64u;
}

const char *bh_usb_status_string(bh_usb_status_t status)
{
    switch (status) {
    case BH_USB_OK:
        return "OK";
    case BH_USB_IN_PROGRESS:
        return "IN_PROGRESS";
    case BH_USB_ERR_INVALID_ARG:
        return "INVALID_ARG";
    case BH_USB_ERR_NO_DEVICE:
        return "NO_DEVICE";
    case BH_USB_ERR_NO_SPACE:
        return "NO_SPACE";
    case BH_USB_ERR_LIMIT:
        return "LIMIT";
    case BH_USB_ERR_BUSY:
        return "BUSY";
    case BH_USB_ERR_TIMEOUT:
        return "TIMEOUT";
    case BH_USB_ERR_CANCELLED:
        return "CANCELLED";
    case BH_USB_ERR_STALL:
        return "STALL";
    case BH_USB_ERR_IO:
        return "IO";
    case BH_USB_ERR_PROTOCOL:
        return "PROTOCOL";
    case BH_USB_ERR_DISCONNECTED:
        return "DISCONNECTED";
    case BH_USB_ERR_STALE:
        return "STALE";
    case BH_USB_ERR_BAD_STATE:
        return "BAD_STATE";
    case BH_USB_ERR_DESCRIPTOR:
        return "DESCRIPTOR";
    case BH_USB_ERR_UNSUPPORTED:
        return "UNSUPPORTED";
    case BH_USB_ERR_NO_ADDRESS:
        return "NO_ADDRESS";
    case BH_USB_ERR_NOT_FOUND:
        return "NOT_FOUND";
    case BH_USB_ERR_OVER_CURRENT:
        return "OVER_CURRENT";
    case BH_USB_ERR_CONTROLLER:
        return "CONTROLLER";
    }
    return "UNKNOWN";
}

const char *bh_usb_speed_string(bh_usb_speed_t speed)
{
    switch (speed) {
    case BH_USB_SPEED_LOW:
        return "LOW";
    case BH_USB_SPEED_FULL:
        return "FULL";
    case BH_USB_SPEED_HIGH:
        return "HIGH";
    case BH_USB_SPEED_UNKNOWN:
        return "UNKNOWN";
    }
    return "UNKNOWN";
}

bh_usb_status_t bh_usb_setup_encode(const bh_usb_setup_packet_t *pkt, uint8_t wire[8])
{
    if (!pkt || !wire) {
        return BH_USB_ERR_INVALID_ARG;
    }
    wire[0] = pkt->bmRequestType;
    wire[1] = pkt->bRequest;
    write_le16(&wire[2], pkt->wValue);
    write_le16(&wire[4], pkt->wIndex);
    write_le16(&wire[6], pkt->wLength);
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_setup_decode(const uint8_t wire[8], bh_usb_setup_packet_t *out)
{
    if (!wire || !out) {
        return BH_USB_ERR_INVALID_ARG;
    }
    out->bmRequestType = wire[0];
    out->bRequest = wire[1];
    out->wValue = read_le16(&wire[2]);
    out->wIndex = read_le16(&wire[4]);
    out->wLength = read_le16(&wire[6]);
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_make_get_descriptor_setup(uint8_t desc_type, uint8_t desc_index,
                                                 uint16_t lang_id, uint16_t length,
                                                 bh_usb_setup_packet_t *out)
{
    if (!out || desc_type == 0u || length == 0u) {
        return BH_USB_ERR_INVALID_ARG;
    }
    out->bmRequestType = (uint8_t)(BH_USB_REQTYPE_DIR_IN | BH_USB_REQTYPE_TYPE_STANDARD |
                                   BH_USB_REQTYPE_RECIP_DEVICE);
    out->bRequest = BH_USB_REQ_GET_DESCRIPTOR;
    out->wValue = (uint16_t)(((uint16_t)desc_type << 8) | (uint16_t)desc_index);
    out->wIndex = lang_id;
    out->wLength = length;
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_make_set_address_setup(uint8_t address,
                                              bh_usb_setup_packet_t *out)
{
    if (!out || address < BH_USB_MIN_DEVICE_ADDR || address > BH_USB_MAX_DEVICE_ADDR) {
        return BH_USB_ERR_INVALID_ARG;
    }
    out->bmRequestType = (uint8_t)(BH_USB_REQTYPE_DIR_OUT | BH_USB_REQTYPE_TYPE_STANDARD |
                                   BH_USB_REQTYPE_RECIP_DEVICE);
    out->bRequest = BH_USB_REQ_SET_ADDRESS;
    out->wValue = (uint16_t)address;
    out->wIndex = 0u;
    out->wLength = 0u;
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_make_set_config_setup(uint8_t config_value,
                                             bh_usb_setup_packet_t *out)
{
    if (!out) {
        return BH_USB_ERR_INVALID_ARG;
    }
    out->bmRequestType = (uint8_t)(BH_USB_REQTYPE_DIR_OUT | BH_USB_REQTYPE_TYPE_STANDARD |
                                   BH_USB_REQTYPE_RECIP_DEVICE);
    out->bRequest = BH_USB_REQ_SET_CONFIGURATION;
    out->wValue = (uint16_t)config_value;
    out->wIndex = 0u;
    out->wLength = 0u;
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_make_get_config_setup(bh_usb_setup_packet_t *out)
{
    if (!out) {
        return BH_USB_ERR_INVALID_ARG;
    }
    out->bmRequestType = (uint8_t)(BH_USB_REQTYPE_DIR_IN | BH_USB_REQTYPE_TYPE_STANDARD |
                                   BH_USB_REQTYPE_RECIP_DEVICE);
    out->bRequest = BH_USB_REQ_GET_CONFIGURATION;
    out->wValue = 0u;
    out->wIndex = 0u;
    out->wLength = 1u;
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_make_set_interface_setup(uint8_t interface_number,
                                                uint8_t alt_setting,
                                                bh_usb_setup_packet_t *out)
{
    if (!out) {
        return BH_USB_ERR_INVALID_ARG;
    }
    out->bmRequestType = (uint8_t)(BH_USB_REQTYPE_DIR_OUT | BH_USB_REQTYPE_TYPE_STANDARD |
                                   BH_USB_REQTYPE_RECIP_IFACE);
    out->bRequest = BH_USB_REQ_SET_INTERFACE;
    out->wValue = (uint16_t)alt_setting;
    out->wIndex = (uint16_t)interface_number;
    out->wLength = 0u;
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_control_prepare(uint32_t port, uint8_t device_address,
                                       uint8_t ep0_max_packet_size,
                                       bh_usb_speed_t speed,
                                       const bh_usb_setup_packet_t *setup,
                                       uint8_t *data, uint16_t length,
                                       uint64_t timeout_ns,
                                       bh_usb_control_request_t *out)
{
    if (!setup || !out) {
        return BH_USB_ERR_INVALID_ARG;
    }
    if (device_address > BH_USB_MAX_DEVICE_ADDR || !valid_ep0_mps(ep0_max_packet_size)) {
        return BH_USB_ERR_INVALID_ARG;
    }
    if (length != setup->wLength) {
        return BH_USB_ERR_INVALID_ARG;
    }
    if (length > 0u && !data) {
        return BH_USB_ERR_INVALID_ARG;
    }
    if (timeout_ns == 0u) {
        return BH_USB_ERR_INVALID_ARG;
    }

    bh_usb_dir_t dir = ((setup->bmRequestType & BH_USB_REQTYPE_DIR_MASK) != 0u)
                           ? BH_USB_DIR_IN
                           : BH_USB_DIR_OUT;

    bh_usb_control_request_t req;
    req.port = port;
    req.device_address = device_address;
    req.ep0_max_packet_size = ep0_max_packet_size;
    req.speed = speed;
    req.direction = dir;
    req.setup = *setup;
    bh_usb_status_t st = bh_usb_setup_encode(setup, req.setup_wire);
    if (st != BH_USB_OK) {
        return st;
    }
    req.data = (length > 0u) ? data : NULL;
    req.length = length;
    req.timeout_ns = timeout_ns;

    *out = req;
    return BH_USB_OK;
}
