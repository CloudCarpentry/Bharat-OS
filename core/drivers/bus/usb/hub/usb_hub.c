// SPDX-License-Identifier: MIT
#include "usb_hub.h"
#include "usb_control.h"

static uint16_t read_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static size_t hub_bitmap_bytes(uint8_t ports)
{
    /* bit 0 is reserved for the hub itself. */
    return (size_t)((ports + 1u + 7u) / 8u);
}

bh_usb_status_t bh_usb_hub_parse_descriptor(const uint8_t *buf, size_t len,
                                           bh_usb_hub_descriptor_t *out)
{
    if (!buf || !out || len < 7u) {
        return BH_USB_ERR_INVALID_ARG;
    }

    size_t bLength = buf[0];
    if (bLength < 7u || bLength > len || bLength > 255u) {
        return BH_USB_ERR_DESCRIPTOR;
    }
    if (buf[1] != BH_USB_HUB_DESCRIPTOR_TYPE) {
        return BH_USB_ERR_DESCRIPTOR;
    }

    uint8_t ports = buf[2];
    if (ports == 0u) {
        return BH_USB_ERR_DESCRIPTOR;
    }

    uint16_t chars = read_le16(&buf[3]);
    /* Reserved bits 8..15 must be zero. */
    if ((chars & 0xFF00u) != 0u) {
        return BH_USB_ERR_DESCRIPTOR;
    }
    uint8_t power_mode = (uint8_t)(chars & BH_USB_HUB_CHAR_POWER_MASK);
    if (power_mode == 0x03u) {
        return BH_USB_ERR_DESCRIPTOR;
    }
    uint8_t oc_mode = (uint8_t)((chars & BH_USB_HUB_CHAR_OVERCURRENT_MASK) >> 3);
    if (oc_mode == 0x03u) {
        return BH_USB_ERR_DESCRIPTOR;
    }
    uint8_t tt_think = (uint8_t)((chars & BH_USB_HUB_CHAR_TT_THINK_MASK) >> 5);
    (void)tt_think;

    size_t bitmap_bytes = hub_bitmap_bytes(ports);
    if (bitmap_bytes > BH_USB_HUB_DESC_MAX_BITMAP_BYTES) {
        return BH_USB_ERR_LIMIT;
    }
    size_t expected = 7u + (bitmap_bytes * 2u);
    if (bLength != expected) {
        return BH_USB_ERR_DESCRIPTOR;
    }
    if (len < expected) {
        return BH_USB_ERR_DESCRIPTOR;
    }

    /* Zero output. */
    uint8_t *p = (uint8_t *)out;
    for (size_t i = 0u; i < sizeof(*out); i++) {
        p[i] = 0u;
    }

    out->bLength = (uint8_t)bLength;
    out->bDescriptorType = buf[1];
    out->bNbrPorts = ports;
    out->wHubCharacteristics = chars;
    out->bPwrOn2PwrGood = buf[5];
    out->bHubContrCurrent = buf[6];
    out->bitmap_bytes = (uint8_t)bitmap_bytes;

    for (size_t i = 0u; i < bitmap_bytes; i++) {
        out->device_removable[i] = buf[7u + i];
        out->port_pwr_ctrl_mask[i] = buf[7u + bitmap_bytes + i];
    }

    return BH_USB_OK;
}

bh_usb_status_t bh_usb_hub_decode_hub_status(const uint8_t *buf, size_t len,
                                            bh_usb_hub_status_t *out)
{
    if (!buf || !out || len < 4u) {
        return BH_USB_ERR_INVALID_ARG;
    }
    if (!out) {
        return BH_USB_ERR_INVALID_ARG;
    }

    uint16_t status = read_le16(&buf[0]);
    uint16_t change = read_le16(&buf[2]);

    uint8_t *p = (uint8_t *)out;
    for (size_t i = 0u; i < sizeof(*out); i++) {
        p[i] = 0u;
    }
    out->wHubStatus = status;
    out->wHubChange = change;
    out->local_power_good = (status & 0x0001u) == 0u; /* 0 = good */
    out->over_current = (status & 0x0002u) != 0u;
    out->local_power_changed = (change & 0x0001u) != 0u;
    out->over_current_changed = (change & 0x0002u) != 0u;
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_hub_decode_port_status(const uint8_t *buf, size_t len,
                                             bh_usb_hub_port_status_t *out)
{
    if (!buf || !out || len < 4u) {
        return BH_USB_ERR_INVALID_ARG;
    }

    uint16_t status = read_le16(&buf[0]);
    uint16_t change = read_le16(&buf[2]);

    uint8_t *p = (uint8_t *)out;
    for (size_t i = 0u; i < sizeof(*out); i++) {
        p[i] = 0u;
    }
    out->wPortStatus = status;
    out->wPortChange = change;
    out->connected = (status & 0x0001u) != 0u;
    out->enabled = (status & 0x0002u) != 0u;
    out->suspended = (status & 0x0004u) != 0u;
    out->over_current = (status & 0x0008u) != 0u;
    out->reset = (status & 0x0010u) != 0u;
    out->powered = (status & 0x0100u) != 0u;
    out->low_speed = (status & 0x0200u) != 0u;
    out->connect_changed = (change & 0x0001u) != 0u;
    out->enable_changed = (change & 0x0002u) != 0u;
    out->suspend_changed = (change & 0x0004u) != 0u;
    out->over_current_changed = (change & 0x0008u) != 0u;
    out->reset_changed = (change & 0x0010u) != 0u;
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_hub_parse_change_bitmap(const uint8_t *buf, size_t len,
                                               uint8_t port_count,
                                               bool *out_changed,
                                               size_t out_changed_size)
{
    if (!buf || !out_changed || port_count == 0u || out_changed_size < (size_t)port_count) {
        return BH_USB_ERR_INVALID_ARG;
    }

    size_t required = (size_t)((port_count + 7u) / 8u);
    if (len < required) {
        return BH_USB_ERR_PROTOCOL; /* truncated */
    }

    for (uint8_t i = 0u; i < port_count; i++) {
        out_changed[i] = false;
    }

    for (uint8_t port = 1u; port <= port_count; port++) {
        size_t byte_index = (size_t)((port - 1u) / 8u);
        uint8_t bit = (uint8_t)(1u << ((port - 1u) % 8u));
        if (byte_index < len && (buf[byte_index] & bit) != 0u) {
            out_changed[port - 1u] = true;
        }
    }
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_hub_get_changed_ports(const uint8_t *buf, size_t len,
                                             uint8_t port_count,
                                             uint8_t *out_ports,
                                             size_t capacity,
                                             size_t *out_count)
{
    if (!out_ports || !out_count || port_count == 0u) {
        return BH_USB_ERR_INVALID_ARG;
    }
    bool changed[256];
    /* bounded: port_count <= 255 */
    /* port_count is uint8_t; no need check */
    bh_usb_status_t st = bh_usb_hub_parse_change_bitmap(buf, len, port_count, changed, port_count);
    if (st != BH_USB_OK) {
        return st;
    }

    size_t count = 0u;
    for (uint8_t p = 1u; p <= port_count; p++) {
        if (changed[p - 1u]) {
            if (count >= capacity) {
                return BH_USB_ERR_LIMIT;
            }
            out_ports[count++] = p;
        }
    }
    *out_count = count;
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_hub_validate_hub_device(const bh_usb_device_desc_t *dev,
                                              bh_usb_speed_t speed,
                                              bh_usb_hub_tt_mode_t *out_tt_mode)
{
    if (!dev || !out_tt_mode) {
        return BH_USB_ERR_INVALID_ARG;
    }
    if (speed == BH_USB_SPEED_UNKNOWN) {
        return BH_USB_ERR_UNSUPPORTED;
    }
    if (dev->bcdUSB >= 0x0300u) {
        return BH_USB_ERR_UNSUPPORTED;
    }
    if (dev->bDeviceClass != BH_USB_CLASS_HUB) {
        return BH_USB_ERR_DESCRIPTOR;
    }
    if (dev->bDeviceSubClass != 0u) {
        return BH_USB_ERR_DESCRIPTOR;
    }
    uint8_t proto = dev->bDeviceProtocol;
    bh_usb_hub_tt_mode_t mode = BH_USB_HUB_TT_NONE;
    if (proto == 0u) {
        mode = BH_USB_HUB_TT_NONE;
    } else if (proto == 1u) {
        mode = BH_USB_HUB_TT_SINGLE;
        if (speed != BH_USB_SPEED_HIGH) {
            return BH_USB_ERR_UNSUPPORTED;
        }
    } else if (proto == 2u) {
        mode = BH_USB_HUB_TT_MULTI;
        if (speed != BH_USB_SPEED_HIGH) {
            return BH_USB_ERR_UNSUPPORTED;
        }
    } else {
        return BH_USB_ERR_DESCRIPTOR;
    }
    *out_tt_mode = mode;
    return BH_USB_OK;
}

/* Request builders. */
static bh_usb_status_t make_feature_setup(uint8_t bmRequestType, uint8_t bRequest,
                                         uint16_t wValue, uint16_t wIndex,
                                         bh_usb_setup_packet_t *out)
{
    if (!out) {
        return BH_USB_ERR_INVALID_ARG;
    }
    bh_usb_setup_packet_t pkt;
    pkt.bmRequestType = bmRequestType;
    pkt.bRequest = bRequest;
    pkt.wValue = wValue;
    pkt.wIndex = wIndex;
    pkt.wLength = 0u;
    *out = pkt;
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_hub_make_get_hub_status_setup(bh_usb_setup_packet_t *out)
{
    if (!out) return BH_USB_ERR_INVALID_ARG;
    bh_usb_setup_packet_t pkt;
    pkt.bmRequestType = 0xA0u;
    pkt.bRequest = BH_USB_REQ_GET_STATUS;
    pkt.wValue = 0u;
    pkt.wIndex = 0u;
    pkt.wLength = 4u;
    *out = pkt;
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_hub_make_get_port_status_setup(uint8_t port,
                                                      bh_usb_setup_packet_t *out)
{
    if (!out || port == 0u) {
        return BH_USB_ERR_INVALID_ARG;
    }
    bh_usb_setup_packet_t pkt;
    pkt.bmRequestType = 0xA3u;
    pkt.bRequest = BH_USB_REQ_GET_STATUS;
    pkt.wValue = 0u;
    pkt.wIndex = port;
    pkt.wLength = 4u;
    *out = pkt;
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_hub_make_set_port_feature_setup(uint8_t port,
                                                      uint16_t feature,
                                                      bh_usb_setup_packet_t *out)
{
    if (!out || port == 0u) return BH_USB_ERR_INVALID_ARG;
    return make_feature_setup(0x23u, BH_USB_REQ_SET_FEATURE, feature, port, out);
}

bh_usb_status_t bh_usb_hub_make_clear_port_feature_setup(uint8_t port,
                                                        uint16_t feature,
                                                        bh_usb_setup_packet_t *out)
{
    if (!out || port == 0u) return BH_USB_ERR_INVALID_ARG;
    return make_feature_setup(0x23u, BH_USB_REQ_CLEAR_FEATURE, feature, port, out);
}

bh_usb_status_t bh_usb_hub_make_clear_hub_feature_setup(uint16_t feature,
                                                       bh_usb_setup_packet_t *out)
{
    if (!out) return BH_USB_ERR_INVALID_ARG;
    return make_feature_setup(0x20u, BH_USB_REQ_CLEAR_FEATURE, feature, 0u, out);
}

bh_usb_status_t bh_usb_hub_make_port_power_on_setup(uint8_t port,
                                                   bh_usb_setup_packet_t *out)
{
    return bh_usb_hub_make_set_port_feature_setup(port, BH_USB_HUB_PORT_FEATURE_POWER, out);
}

bh_usb_status_t bh_usb_hub_make_port_power_off_setup(uint8_t port,
                                                    bh_usb_setup_packet_t *out)
{
    return bh_usb_hub_make_clear_port_feature_setup(port, BH_USB_HUB_PORT_FEATURE_POWER, out);
}

bh_usb_status_t bh_usb_hub_make_port_reset_setup(uint8_t port,
                                                bh_usb_setup_packet_t *out)
{
    return bh_usb_hub_make_set_port_feature_setup(port, BH_USB_HUB_PORT_FEATURE_RESET, out);
}

bh_usb_status_t bh_usb_hub_make_port_suspend_setup(uint8_t port,
                                                  bh_usb_setup_packet_t *out)
{
    return bh_usb_hub_make_set_port_feature_setup(port, BH_USB_HUB_PORT_FEATURE_SUSPEND, out);
}

bh_usb_status_t bh_usb_hub_make_port_resume_setup(uint8_t port,
                                                 bh_usb_setup_packet_t *out)
{
    return bh_usb_hub_make_clear_port_feature_setup(port, BH_USB_HUB_PORT_FEATURE_SUSPEND, out);
}

uint8_t bh_usb_hub_power_switching_mode(const bh_usb_hub_descriptor_t *desc)
{
    if (!desc) return 0u;
    return (uint8_t)(desc->wHubCharacteristics & BH_USB_HUB_CHAR_POWER_MASK);
}

uint8_t bh_usb_hub_overcurrent_mode(const bh_usb_hub_descriptor_t *desc)
{
    if (!desc) return 0u;
    return (uint8_t)((desc->wHubCharacteristics & BH_USB_HUB_CHAR_OVERCURRENT_MASK) >> 3);
}

bool bh_usb_hub_is_compound(const bh_usb_hub_descriptor_t *desc)
{
    if (!desc) return false;
    return (desc->wHubCharacteristics & BH_USB_HUB_CHAR_COMPOUND) != 0u;
}

bool bh_usb_hub_has_port_indicators(const bh_usb_hub_descriptor_t *desc)
{
    if (!desc) return false;
    return (desc->wHubCharacteristics & BH_USB_HUB_CHAR_PORT_INDICATORS) != 0u;
}