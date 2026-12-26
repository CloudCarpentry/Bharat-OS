// SPDX-License-Identifier: MIT
#include "usb_virtual_device.h"
#include "usb_control.h"
#include "usb_descriptor.h"

static void copy_bytes(uint8_t *dst, const uint8_t *src, size_t len)
{
    for (size_t i = 0u; i < len; i++) {
        dst[i] = src[i];
    }
}

void bh_usb_vdev_init(bh_usb_vdev_t *vdev, bh_usb_speed_t speed,
                      const uint8_t *device_desc, size_t device_desc_len)
{
    if (!vdev) {
        return;
    }
    uint8_t *raw = (uint8_t *)vdev;
    for (size_t i = 0u; i < sizeof(*vdev); i++) {
        raw[i] = 0u;
    }
    vdev->speed = speed;
    vdev->device_desc = device_desc;
    vdev->device_desc_length = device_desc_len;
    vdev->current_address = 0u;
    vdev->current_config = 0u;
}

bh_usb_status_t bh_usb_vdev_add_config(bh_usb_vdev_t *vdev,
                                       const uint8_t *cfg_data,
                                       size_t cfg_len,
                                       uint8_t cfg_value)
{
    if (!vdev || !cfg_data || cfg_len == 0u) {
        return BH_USB_ERR_INVALID_ARG;
    }
    if (vdev->config_count >= BH_USB_VDEV_MAX_CONFIGS) {
        return BH_USB_ERR_NO_SPACE;
    }
    bh_usb_vdev_config_t *slot = &vdev->configs[vdev->config_count++];
    slot->data = cfg_data;
    slot->length = cfg_len;
    slot->value = cfg_value;
    return BH_USB_OK;
}

void bh_usb_vdev_reset(bh_usb_vdev_t *vdev)
{
    if (!vdev) {
        return;
    }
    vdev->current_address = 0u;
    vdev->current_config = 0u;
}

bh_usb_status_t bh_usb_vdev_handle_control(bh_usb_vdev_t *vdev,
                                           const bh_usb_control_request_t *req,
                                           uint16_t *out_transferred)
{
    if (!vdev || !req || !out_transferred) {
        return BH_USB_ERR_INVALID_ARG;
    }
    *out_transferred = 0u;

    if (req->device_address != vdev->current_address) {
        return BH_USB_ERR_NO_DEVICE;
    }

    bh_usb_setup_packet_t setup;
    if (bh_usb_setup_decode(req->setup_wire, &setup) != BH_USB_OK) {
        return BH_USB_ERR_PROTOCOL;
    }

    if (vdev->stall_all ||
        (vdev->stall_on_request && setup.bRequest == vdev->stall_request_code)) {
        return BH_USB_ERR_STALL;
    }

    switch (setup.bRequest) {
    case BH_USB_REQ_GET_DESCRIPTOR: {
        uint8_t desc_type = (uint8_t)(setup.wValue >> 8);
        uint8_t desc_index = (uint8_t)(setup.wValue & 0xFFu);
        if (desc_type == BH_USB_DESC_TYPE_DEVICE) {
            if (!vdev->device_desc || vdev->device_desc_length == 0u) {
                return BH_USB_ERR_STALL;
            }
            size_t avail = vdev->device_desc_length;
            if (vdev->force_short_device_desc &&
                vdev->max_short_device_desc_bytes < avail) {
                avail = vdev->max_short_device_desc_bytes;
            }
            size_t n = (req->length < avail) ? (size_t)req->length : avail;
            if (n > 0u && req->data) {
                copy_bytes(req->data, vdev->device_desc, n);
            }
            *out_transferred = (uint16_t)n;
            return BH_USB_OK;
        }
        if (desc_type == BH_USB_DESC_TYPE_CONFIGURATION) {
            if (desc_index >= vdev->config_count) {
                return BH_USB_ERR_STALL;
            }
            const bh_usb_vdev_config_t *cfg = &vdev->configs[desc_index];
            size_t avail = cfg->length;
            if (vdev->override_config_reply_len && vdev->config_reply_len < avail) {
                avail = vdev->config_reply_len;
            }
            size_t n = (req->length < avail) ? (size_t)req->length : avail;
            if (n > 0u && req->data) {
                copy_bytes(req->data, cfg->data, n);
            }
            *out_transferred = (uint16_t)n;
            return BH_USB_OK;
        }
        return BH_USB_ERR_STALL;
    }

    case BH_USB_REQ_SET_ADDRESS:
        if (setup.wValue == 0u || setup.wValue > 127u) {
            return BH_USB_ERR_STALL;
        }
        vdev->current_address = (uint8_t)setup.wValue;
        *out_transferred = 0u;
        return BH_USB_OK;

    case BH_USB_REQ_SET_CONFIGURATION: {
        uint8_t cfg_val = (uint8_t)(setup.wValue & 0xFFu);
        if (cfg_val == 0u) {
            vdev->current_config = 0u;
            return BH_USB_OK;
        }
        for (uint8_t i = 0u; i < vdev->config_count; i++) {
            if (vdev->configs[i].value == cfg_val) {
                vdev->current_config = cfg_val;
                return BH_USB_OK;
            }
        }
        return BH_USB_ERR_STALL;
    }

    case BH_USB_REQ_GET_CONFIGURATION:
        if (req->length < 1u || !req->data) {
            return BH_USB_ERR_STALL;
        }
        req->data[0] = vdev->current_config;
        *out_transferred = 1u;
        return BH_USB_OK;

    default:
        return BH_USB_ERR_STALL;
    }
}
