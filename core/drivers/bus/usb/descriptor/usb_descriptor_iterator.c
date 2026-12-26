// SPDX-License-Identifier: MIT
#include "usb_descriptor_iterator.h"

bh_usb_desc_status_t bh_usb_descriptor_iter_init(bh_usb_descriptor_iter_t *iter,
                                                 const uint8_t *buf, size_t len)
{
    if (iter == NULL || buf == NULL) {
        return BH_USB_DESC_ERR_INVALID_ARGUMENT;
    }
    iter->buffer = buf;
    iter->length = len;
    iter->offset = 0u;
    iter->count = 0u;
    return BH_USB_DESC_OK;
}

bh_usb_desc_status_t bh_usb_descriptor_iter_next(bh_usb_descriptor_iter_t *iter,
                                                 bh_usb_descriptor_view_t *out)
{
    bh_usb_desc_status_t status;
    size_t remaining;

    if (iter == NULL || out == NULL) {
        return BH_USB_DESC_ERR_INVALID_ARGUMENT;
    }
    if (iter->buffer == NULL) {
        return BH_USB_DESC_ERR_INVALID_ARGUMENT;
    }
    if (iter->offset >= iter->length) {
        return BH_USB_DESC_END;
    }
    if (iter->count >= BH_USB_DESC_MAX_DESCRIPTORS_PER_CONFIGURATION) {
        return BH_USB_DESC_ERR_LIMIT_EXCEEDED;
    }

    remaining = iter->length - iter->offset;
    status = bh_usb_parse_descriptor_header(iter->buffer + iter->offset, remaining, out);
    if (status != BH_USB_DESC_OK) {
        return status;
    }

    iter->offset += (size_t)out->bLength;
    iter->count++;
    return BH_USB_DESC_OK;
}

typedef struct {
    bool present;
    uint8_t alt_count;
    uint8_t alts[BH_USB_DESC_MAX_ALT_SETTINGS];
} usb_iface_state_t;

typedef struct {
    bool active;
    uint8_t interface_number;
    uint8_t alt_setting;
    uint8_t declared_endpoints;
    uint8_t actual_endpoints;
    uint32_t endpoint_mask;
} usb_setting_state_t;

static bh_usb_desc_status_t finalize_setting(usb_setting_state_t *setting)
{
    if (!setting->active) {
        return BH_USB_DESC_OK;
    }
    if (setting->actual_endpoints != setting->declared_endpoints) {
        return BH_USB_DESC_ERR_INVALID_CONFIGURATION;
    }
    setting->active = false;
    return BH_USB_DESC_OK;
}

bh_usb_desc_status_t bh_usb_validate_configuration(const uint8_t *buf, size_t len,
                                                   bh_usb_config_summary_t *out)
{
    bh_usb_config_desc_t cfg;
    bh_usb_desc_status_t status;
    bh_usb_descriptor_iter_t iter;
    bh_usb_descriptor_view_t view;
    usb_iface_state_t ifaces[BH_USB_DESC_MAX_INTERFACES];
    usb_setting_state_t current;
    bh_usb_config_summary_t summary;
    bool endpoint_used[32];
    uint8_t endpoint_owner[32];
    uint32_t total_descriptors = 0u;
    uint32_t interface_descriptors = 0u;
    uint32_t endpoints = 0u;
    uint32_t associations = 0u;
    uint32_t unknown_descriptors = 0u;
    uint32_t distinct_interfaces = 0u;
    uint8_t i;

    if (buf == NULL) {
        return BH_USB_DESC_ERR_INVALID_ARGUMENT;
    }

    status = bh_usb_parse_config_desc(buf, len, &cfg);
    if (status != BH_USB_DESC_OK) {
        return status;
    }
    if ((size_t)cfg.wTotalLength > len) {
        return BH_USB_DESC_ERR_TRUNCATED;
    }

    for (i = 0u; i < BH_USB_DESC_MAX_INTERFACES; i++) {
        ifaces[i].present = false;
        ifaces[i].alt_count = 0u;
    }
    for (i = 0u; i < 32u; i++) {
        endpoint_used[i] = false;
        endpoint_owner[i] = 0u;
    }
    current.active = false;
    current.interface_number = 0u;
    current.alt_setting = 0u;
    current.declared_endpoints = 0u;
    current.actual_endpoints = 0u;
    current.endpoint_mask = 0u;

    status = bh_usb_descriptor_iter_init(&iter, buf, (size_t)cfg.wTotalLength);
    if (status != BH_USB_DESC_OK) {
        return status;
    }

    /* Consume and verify the leading configuration descriptor. */
    status = bh_usb_descriptor_iter_next(&iter, &view);
    if (status != BH_USB_DESC_OK) {
        return status;
    }
    if (view.bDescriptorType != BH_USB_DESC_TYPE_CONFIGURATION ||
        view.bLength != BH_USB_DESC_CONFIGURATION_SIZE) {
        return BH_USB_DESC_ERR_INVALID_CONFIGURATION;
    }
    total_descriptors = 1u;

    for (;;) {
        status = bh_usb_descriptor_iter_next(&iter, &view);
        if (status == BH_USB_DESC_END) {
            break;
        }
        if (status != BH_USB_DESC_OK) {
            return status;
        }
        if (total_descriptors >= BH_USB_DESC_MAX_DESCRIPTORS_PER_CONFIGURATION) {
            return BH_USB_DESC_ERR_LIMIT_EXCEEDED;
        }
        total_descriptors++;

        switch (view.bDescriptorType) {
        case BH_USB_DESC_TYPE_INTERFACE: {
            bh_usb_interface_desc_t intf;
            usb_iface_state_t *state;
            uint8_t alt_index;

            status = bh_usb_parse_interface_desc(view.raw, view.raw_length, &intf);
            if (status != BH_USB_DESC_OK) {
                return status;
            }
            status = finalize_setting(&current);
            if (status != BH_USB_DESC_OK) {
                return status;
            }
            if (intf.bInterfaceNumber >= cfg.bNumInterfaces) {
                return BH_USB_DESC_ERR_INVALID_CONFIGURATION;
            }
            state = &ifaces[intf.bInterfaceNumber];
            if (!state->present) {
                if (distinct_interfaces >= BH_USB_DESC_MAX_INTERFACES) {
                    return BH_USB_DESC_ERR_LIMIT_EXCEEDED;
                }
                state->present = true;
                distinct_interfaces++;
            }
            for (alt_index = 0u; alt_index < state->alt_count; alt_index++) {
                if (state->alts[alt_index] == intf.bAlternateSetting) {
                    return BH_USB_DESC_ERR_DUPLICATE;
                }
            }
            if (state->alt_count >= BH_USB_DESC_MAX_ALT_SETTINGS) {
                return BH_USB_DESC_ERR_LIMIT_EXCEEDED;
            }
            state->alts[state->alt_count] = intf.bAlternateSetting;
            state->alt_count++;
            if (interface_descriptors >= 255u) {
                return BH_USB_DESC_ERR_LIMIT_EXCEEDED;
            }
            interface_descriptors++;

            current.active = true;
            current.interface_number = intf.bInterfaceNumber;
            current.alt_setting = intf.bAlternateSetting;
            current.declared_endpoints = intf.bNumEndpoints;
            current.actual_endpoints = 0u;
            current.endpoint_mask = 0u;
            break;
        }
        case BH_USB_DESC_TYPE_ENDPOINT: {
            bh_usb_endpoint_desc_t ep;
            uint32_t ep_index;
            uint32_t mask_bit;

            status = bh_usb_parse_endpoint_desc(view.raw, view.raw_length, &ep);
            if (status != BH_USB_DESC_OK) {
                return status;
            }
            if (!current.active) {
                return BH_USB_DESC_ERR_INVALID_CONFIGURATION;
            }
            ep_index = (ep.is_in ? 16u : 0u) | (uint32_t)ep.endpoint_number;
            mask_bit = 1u << ep_index;
            /* Duplicate within the same alternate setting. */
            if ((current.endpoint_mask & mask_bit) != 0u) {
                return BH_USB_DESC_ERR_DUPLICATE;
            }
            /*
             * Endpoint addresses are device-wide. Alternate settings of the
             * same interface are mutually exclusive and may reuse an address;
             * two different interfaces may be active together, so they may
             * not share one.
             */
            if (endpoint_used[ep_index] &&
                endpoint_owner[ep_index] != current.interface_number) {
                return BH_USB_DESC_ERR_DUPLICATE;
            }
            endpoint_used[ep_index] = true;
            endpoint_owner[ep_index] = current.interface_number;
            if (current.actual_endpoints >= current.declared_endpoints) {
                return BH_USB_DESC_ERR_INVALID_CONFIGURATION;
            }
            current.endpoint_mask |= mask_bit;
            current.actual_endpoints++;
            if (endpoints >= 255u) {
                return BH_USB_DESC_ERR_LIMIT_EXCEEDED;
            }
            endpoints++;
            break;
        }
        case BH_USB_DESC_TYPE_INTERFACE_ASSOCIATION: {
            bh_usb_interface_association_desc_t iad;
            uint32_t end_interface;

            status = bh_usb_parse_iad_desc(view.raw, view.raw_length, &iad);
            if (status != BH_USB_DESC_OK) {
                return status;
            }
            end_interface = (uint32_t)iad.bFirstInterface + (uint32_t)iad.bInterfaceCount;
            if (end_interface > (uint32_t)cfg.bNumInterfaces) {
                return BH_USB_DESC_ERR_INVALID_CONFIGURATION;
            }
            if (associations >= BH_USB_DESC_MAX_INTERFACE_ASSOCIATIONS) {
                return BH_USB_DESC_ERR_LIMIT_EXCEEDED;
            }
            associations++;
            break;
        }
        case BH_USB_DESC_TYPE_DEVICE:
        case BH_USB_DESC_TYPE_CONFIGURATION:
        case BH_USB_DESC_TYPE_STRING:
        case BH_USB_DESC_TYPE_DEVICE_QUALIFIER:
        case BH_USB_DESC_TYPE_OTHER_SPEED_CONFIGURATION:
            /* These standard descriptors are not valid inside a config bundle. */
            return BH_USB_DESC_ERR_INVALID_CONFIGURATION;
        default:
            /* Class-specific, vendor-specific and unknown descriptors. */
            unknown_descriptors++;
            break;
        }
    }

    status = finalize_setting(&current);
    if (status != BH_USB_DESC_OK) {
        return status;
    }

    if (distinct_interfaces != (uint32_t)cfg.bNumInterfaces) {
        return BH_USB_DESC_ERR_INVALID_CONFIGURATION;
    }
    for (i = 0u; i < cfg.bNumInterfaces; i++) {
        bool has_alt_zero = false;
        uint8_t alt_index;

        if (!ifaces[i].present) {
            return BH_USB_DESC_ERR_INVALID_CONFIGURATION;
        }
        for (alt_index = 0u; alt_index < ifaces[i].alt_count; alt_index++) {
            if (ifaces[i].alts[alt_index] == 0u) {
                has_alt_zero = true;
                break;
            }
        }
        if (!has_alt_zero) {
            return BH_USB_DESC_ERR_INVALID_CONFIGURATION;
        }
    }

    summary.wTotalLength = cfg.wTotalLength;
    summary.declared_interfaces = cfg.bNumInterfaces;
    summary.distinct_interfaces = (uint8_t)distinct_interfaces;
    summary.interface_descriptors = (uint8_t)interface_descriptors;
    summary.endpoints = (uint8_t)endpoints;
    summary.interface_associations = (uint8_t)associations;
    summary.unknown_descriptors = (uint8_t)unknown_descriptors;
    summary.total_descriptors = (uint8_t)total_descriptors;
    if (out != NULL) {
        *out = summary;
    }
    return BH_USB_DESC_OK;
}
