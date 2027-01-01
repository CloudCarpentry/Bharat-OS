// SPDX-License-Identifier: MIT
#include "usb_msc_interface.h"
#include "usb_descriptor_iterator.h"

const char *bh_usb_msc_status_string(bh_usb_msc_status_t status)
{
    switch (status) {
    case BH_USB_MSC_STATUS_OK:
        return "ok";
    case BH_USB_MSC_STATUS_IN_PROGRESS:
        return "in progress";
    case BH_USB_MSC_ERR_INVALID_ARG:
        return "invalid argument";
    case BH_USB_MSC_ERR_DESCRIPTOR:
        return "invalid descriptor bundle";
    case BH_USB_MSC_ERR_NO_INTERFACE:
        return "no mass storage interface";
    case BH_USB_MSC_ERR_UNSUPPORTED_CLASS:
        return "unsupported interface class";
    case BH_USB_MSC_ERR_UNSUPPORTED_SUBCLASS:
        return "unsupported mass storage subclass";
    case BH_USB_MSC_ERR_UNSUPPORTED_TRANSPORT:
        return "unsupported mass storage transport protocol";
    case BH_USB_MSC_ERR_INVALID_ALT_SETTING:
        return "invalid alternate setting";
    case BH_USB_MSC_ERR_INVALID_ENDPOINT:
        return "invalid bulk endpoint configuration";
    case BH_USB_MSC_ERR_LUN_OUT_OF_RANGE:
        return "logical unit number out of range";
    case BH_USB_MSC_ERR_NO_SPACE:
        return "no space";
    case BH_USB_MSC_ERR_OVERFLOW:
        return "arithmetic overflow";
    case BH_USB_MSC_ERR_BAD_STATE:
        return "invalid state";
    case BH_USB_MSC_ERR_PROTOCOL:
        return "protocol error";
    case BH_USB_MSC_ERR_BAD_SIGNATURE:
        return "invalid signature";
    case BH_USB_MSC_ERR_BAD_TAG:
        return "command tag mismatch";
    case BH_USB_MSC_ERR_BAD_RESIDUE:
        return "invalid data residue";
    case BH_USB_MSC_ERR_FAILED:
        return "command failed";
    case BH_USB_MSC_ERR_PHASE_ERROR:
        return "command phase error";
    case BH_USB_MSC_ERR_INCOMPLETE:
        return "incomplete transfer";
    case BH_USB_MSC_ERR_TIMEOUT:
        return "timeout";
    case BH_USB_MSC_ERR_CANCELLED:
        return "cancelled";
    case BH_USB_MSC_ERR_STALLED:
        return "endpoint stalled";
    case BH_USB_MSC_ERR_DISCONNECTED:
        return "device disconnected";
    case BH_USB_MSC_ERR_RESET:
        return "reset during transfer";
    case BH_USB_MSC_ERR_IO:
        return "I/O error";
    case BH_USB_MSC_ERR_NO_DEVICE:
        return "no device";
    case BH_USB_MSC_ERR_STALE:
        return "stale completion";
    case BH_USB_MSC_ERR_UNSUPPORTED:
        return "unsupported command";
    case BH_USB_MSC_ERR_CHECK_CONDITION:
        return "check condition";
    case BH_USB_MSC_ERR_MEDIUM_NOT_PRESENT:
        return "medium not present";
    case BH_USB_MSC_ERR_NOT_READY:
        return "device not ready";
    case BH_USB_MSC_ERR_UNIT_ATTENTION:
        return "unit attention";
    case BH_USB_MSC_ERR_WRITE_PROTECTED:
        return "write protected";
    case BH_USB_MSC_ERR_RANGE:
        return "out of range";
    case BH_USB_MSC_ERR_WRITE_DISABLED:
        return "writes disabled";
    default:
        return "unknown status";
    }
}

typedef struct {
    bool active;
    bool supported;
    bool alt_error;
    bool endpoint_error;
    uint8_t interface_number;
    uint8_t alt_setting;
    bh_usb_interface_desc_t desc;
    uint8_t endpoint_count;
    bh_usb_endpoint_desc_t bulk_in;
    bh_usb_endpoint_desc_t bulk_out;
    bool has_bulk_in;
    bool has_bulk_out;
} iface_scan_t;

static void finalize_scan(iface_scan_t *scan, bh_usb_msc_interface_t *candidate,
                          bool *have_candidate, bool *saw_ms_class,
                          bool *saw_unsupported_subclass,
                          bool *saw_unsupported_transport)
{
    if (!scan->active) {
        return;
    }
    if (scan->desc.bInterfaceClass == BH_USB_MSC_CLASS_MASS_STORAGE) {
        *saw_ms_class = true;
        if (scan->desc.bInterfaceSubClass != BH_USB_MSC_SUBCLASS_SCSI) {
            *saw_unsupported_subclass = true;
            scan->active = false;
            return;
        }
        if (scan->desc.bInterfaceProtocol != BH_USB_MSC_PROTOCOL_BOT) {
            *saw_unsupported_transport = true;
            scan->active = false;
            return;
        }
        scan->supported = true;
    }
    if (!scan->supported) {
        scan->active = false;
        return;
    }
    if (scan->alt_setting != 0u) {
        scan->alt_error = true;
        scan->active = false;
        return;
    }
    if (scan->endpoint_count != 2u || !scan->has_bulk_in || !scan->has_bulk_out ||
        scan->desc.bNumEndpoints != 2u) {
        scan->endpoint_error = true;
        scan->active = false;
        return;
    }
    if (!*have_candidate && candidate != NULL) {
        candidate->interface_number = scan->interface_number;
        candidate->alternate_setting = scan->alt_setting;
        candidate->interface_class = scan->desc.bInterfaceClass;
        candidate->interface_subclass = scan->desc.bInterfaceSubClass;
        candidate->interface_protocol = scan->desc.bInterfaceProtocol;
        candidate->bulk_in = scan->bulk_in;
        candidate->bulk_out = scan->bulk_out;
        candidate->max_lun = BH_USB_MSC_DEFAULT_MAX_LUN;
        *have_candidate = true;
    }
    scan->active = false;
}

bh_usb_msc_status_t bh_usb_msc_find_interface(const uint8_t *config_buf, size_t len,
                                              bh_usb_msc_interface_t *out)
{
    bh_usb_config_desc_t cfg;
    bh_usb_desc_status_t dstatus;
    bh_usb_descriptor_iter_t iter;
    bh_usb_descriptor_view_t view;
    iface_scan_t scan;
    bh_usb_msc_interface_t candidate;
    bool have_candidate = false;
    bool saw_ms_class = false;
    bool saw_unsupported_subclass = false;
    bool saw_unsupported_transport = false;
    bool alt_error = false;
    bool endpoint_error = false;

    if (config_buf == NULL || out == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }

    dstatus = bh_usb_parse_config_desc(config_buf, len, &cfg);
    if (dstatus != BH_USB_DESC_OK) {
        return BH_USB_MSC_ERR_DESCRIPTOR;
    }
    dstatus = bh_usb_validate_configuration(config_buf, len, NULL);
    if (dstatus != BH_USB_DESC_OK) {
        return BH_USB_MSC_ERR_DESCRIPTOR;
    }

    scan.active = false;
    scan.supported = false;
    scan.alt_error = false;
    scan.endpoint_error = false;
    scan.interface_number = 0u;
    scan.alt_setting = 0u;
    scan.endpoint_count = 0u;
    scan.has_bulk_in = false;
    scan.has_bulk_out = false;

    dstatus = bh_usb_descriptor_iter_init(&iter, config_buf, len);
    if (dstatus != BH_USB_DESC_OK) {
        return BH_USB_MSC_ERR_DESCRIPTOR;
    }
    for (;;) {
        dstatus = bh_usb_descriptor_iter_next(&iter, &view);
        if (dstatus == BH_USB_DESC_END) {
            break;
        }
        if (dstatus != BH_USB_DESC_OK) {
            return BH_USB_MSC_ERR_DESCRIPTOR;
        }
        if (view.bDescriptorType == BH_USB_DESC_TYPE_INTERFACE) {
            bh_usb_interface_desc_t intf;
            finalize_scan(&scan, &candidate, &have_candidate, &saw_ms_class,
                          &saw_unsupported_subclass, &saw_unsupported_transport);
            if (scan.alt_error) {
                alt_error = true;
            }
            if (scan.endpoint_error) {
                endpoint_error = true;
            }
            dstatus = bh_usb_parse_interface_desc(view.raw, view.raw_length, &intf);
            if (dstatus != BH_USB_DESC_OK) {
                return BH_USB_MSC_ERR_DESCRIPTOR;
            }
            scan.active = true;
            scan.supported = false;
            scan.alt_error = false;
            scan.endpoint_error = false;
            scan.interface_number = intf.bInterfaceNumber;
            scan.alt_setting = intf.bAlternateSetting;
            scan.desc = intf;
            scan.endpoint_count = 0u;
            scan.has_bulk_in = false;
            scan.has_bulk_out = false;
        } else if (view.bDescriptorType == BH_USB_DESC_TYPE_ENDPOINT) {
            bh_usb_endpoint_desc_t ep;
            dstatus = bh_usb_parse_endpoint_desc(view.raw, view.raw_length, &ep);
            if (dstatus != BH_USB_DESC_OK) {
                return BH_USB_MSC_ERR_DESCRIPTOR;
            }
            if (!scan.active) {
                continue;
            }
            if (scan.desc.bInterfaceClass != BH_USB_MSC_CLASS_MASS_STORAGE ||
                scan.desc.bInterfaceSubClass != BH_USB_MSC_SUBCLASS_SCSI ||
                scan.desc.bInterfaceProtocol != BH_USB_MSC_PROTOCOL_BOT) {
                continue;
            }
            scan.endpoint_count++;
            if (scan.endpoint_count > 2u) {
                scan.endpoint_error = true;
                continue;
            }
            if (ep.transfer_type != BH_USB_TRANSFER_BULK) {
                scan.endpoint_error = true;
                continue;
            }
            if (ep.is_in) {
                if (scan.has_bulk_in) {
                    scan.endpoint_error = true;
                } else {
                    scan.has_bulk_in = true;
                    scan.bulk_in = ep;
                }
            } else {
                if (scan.has_bulk_out) {
                    scan.endpoint_error = true;
                } else {
                    scan.has_bulk_out = true;
                    scan.bulk_out = ep;
                }
            }
        }
    }
    finalize_scan(&scan, &candidate, &have_candidate, &saw_ms_class,
                  &saw_unsupported_subclass, &saw_unsupported_transport);
    if (scan.alt_error) {
        alt_error = true;
    }
    if (scan.endpoint_error) {
        endpoint_error = true;
    }

    if (alt_error) {
        return BH_USB_MSC_ERR_INVALID_ALT_SETTING;
    }
    if (have_candidate) {
        candidate.config_value = cfg.bConfigurationValue;
        *out = candidate;
        return BH_USB_MSC_STATUS_OK;
    }
    if (endpoint_error) {
        return BH_USB_MSC_ERR_INVALID_ENDPOINT;
    }
    if (saw_unsupported_subclass) {
        return BH_USB_MSC_ERR_UNSUPPORTED_SUBCLASS;
    }
    if (saw_unsupported_transport) {
        return BH_USB_MSC_ERR_UNSUPPORTED_TRANSPORT;
    }
    if (saw_ms_class) {
        return BH_USB_MSC_ERR_INVALID_ENDPOINT;
    }
    return BH_USB_MSC_ERR_NO_INTERFACE;
}

bh_usb_msc_status_t bh_usb_msc_make_get_max_lun_setup(uint8_t interface_number,
                                                      bh_usb_setup_packet_t *out)
{
    if (interface_number > 31u || out == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    out->bmRequestType = BH_USB_MSC_REQ_TYPE_GET_MAX_LUN;
    out->bRequest = BH_USB_MSC_REQ_GET_MAX_LUN;
    out->wValue = 0u;
    out->wIndex = (uint16_t)interface_number;
    out->wLength = 1u;
    return BH_USB_MSC_STATUS_OK;
}

bh_usb_msc_status_t bh_usb_msc_make_reset_setup(uint8_t interface_number,
                                                bh_usb_setup_packet_t *out)
{
    if (interface_number > 31u || out == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    out->bmRequestType = 0x21u; /* OUT | CLASS | INTERFACE */
    out->bRequest = BH_USB_MSC_REQ_RESET;
    out->wValue = 0u;
    out->wIndex = (uint16_t)interface_number;
    out->wLength = 0u;
    return BH_USB_MSC_STATUS_OK;
}

bh_usb_msc_status_t bh_usb_msc_parse_max_lun_response(const uint8_t *data, size_t len,
                                                      uint8_t *out_max_lun)
{
    if (data == NULL || out_max_lun == NULL || len < 1u) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (data[0] > BH_USB_MSC_MAX_LUN) {
        return BH_USB_MSC_ERR_LUN_OUT_OF_RANGE;
    }
    *out_max_lun = data[0];
    return BH_USB_MSC_STATUS_OK;
}

bh_usb_msc_status_t bh_usb_msc_validate_lun(const bh_usb_msc_interface_t *iface,
                                            uint8_t lun)
{
    if (iface == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (iface->max_lun > BH_USB_MSC_MAX_LUN) {
        return BH_USB_MSC_ERR_LUN_OUT_OF_RANGE;
    }
    if (lun > iface->max_lun) {
        return BH_USB_MSC_ERR_LUN_OUT_OF_RANGE;
    }
    return BH_USB_MSC_STATUS_OK;
}
