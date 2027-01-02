#include "usb_cdc_acm.h"
#include "usb_descriptor.h"
#include "usb_descriptor_iterator.h"
#include "usb_transport.h"

#include <string.h>

const char *bh_usb_cdc_acm_status_string(bh_usb_cdc_acm_status_t status)
{
    switch (status) {
    case BH_USB_CDC_ACM_STATUS_OK: return "ok";
    case BH_USB_CDC_ACM_STATUS_IN_PROGRESS: return "in progress";
    case BH_USB_CDC_ACM_ERR_INVALID_ARG: return "invalid argument";
    case BH_USB_CDC_ACM_ERR_DESCRIPTOR: return "invalid descriptor bundle";
    case BH_USB_CDC_ACM_ERR_NO_INTERFACE: return "no cdc acm interface";
    case BH_USB_CDC_ACM_ERR_UNSUPPORTED_CLASS: return "unsupported interface class";
    case BH_USB_CDC_ACM_ERR_UNSUPPORTED_SUBCLASS: return "unsupported subclass";
    case BH_USB_CDC_ACM_ERR_UNSUPPORTED_PROTOCOL: return "unsupported protocol";
    case BH_USB_CDC_ACM_ERR_INVALID_ALT_SETTING: return "invalid alternate setting";
    case BH_USB_CDC_ACM_ERR_INVALID_ENDPOINT: return "invalid endpoint";
    case BH_USB_CDC_ACM_ERR_INVALID_FUNCTIONAL_DESC: return "invalid functional descriptor";
    case BH_USB_CDC_ACM_ERR_NO_ASSOCIATION: return "no control/data association";
    case BH_USB_CDC_ACM_ERR_NO_SPACE: return "no space";
    case BH_USB_CDC_ACM_ERR_OVERFLOW: return "arithmetic overflow";
    case BH_USB_CDC_ACM_ERR_BAD_STATE: return "invalid state";
    case BH_USB_CDC_ACM_ERR_PROTOCOL: return "protocol error";
    case BH_USB_CDC_ACM_ERR_BAD_NOTIFICATION: return "bad notification";
    case BH_USB_CDC_ACM_ERR_TIMEOUT: return "timeout";
    case BH_USB_CDC_ACM_ERR_CANCELLED: return "cancelled";
    case BH_USB_CDC_ACM_ERR_STALLED: return "endpoint stalled";
    case BH_USB_CDC_ACM_ERR_BUSY: return "busy";
    case BH_USB_CDC_ACM_ERR_DISCONNECTED: return "device disconnected";
    case BH_USB_CDC_ACM_ERR_RESET: return "reset during transfer";
    case BH_USB_CDC_ACM_ERR_IO: return "I/O error";
    case BH_USB_CDC_ACM_ERR_NO_DEVICE: return "no device";
    case BH_USB_CDC_ACM_ERR_STALE: return "stale completion";
    case BH_USB_CDC_ACM_ERR_UNSUPPORTED: return "unsupported";
    case BH_USB_CDC_ACM_ERR_INCOMPLETE: return "incomplete transfer";
    case BH_USB_CDC_ACM_ERR_LINE_CODING: return "invalid line coding";
    default: return "unknown status";
    }
}

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_line_coding_encode(
    const bh_usb_cdc_acm_line_coding_t *lc, uint8_t *out, size_t len)
{
    if (lc == NULL || out == NULL || len < BH_USB_CDC_ACM_LINE_CODING_SIZE) {
        return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    }
    bh_usb_cdc_acm_write_le32(out, lc->dwDTERate);
    out[4] = lc->bCharFormat;
    out[5] = lc->bParityType;
    out[6] = lc->bDataBits;
    return BH_USB_CDC_ACM_STATUS_OK;
}

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_line_coding_decode(
    const uint8_t *data, size_t len, bh_usb_cdc_acm_line_coding_t *out)
{
    if (data == NULL || out == NULL || len < BH_USB_CDC_ACM_LINE_CODING_SIZE) {
        return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    }
    out->dwDTERate = bh_usb_cdc_acm_read_le32(data);
    out->bCharFormat = data[4];
    out->bParityType = data[5];
    out->bDataBits = data[6];
    return BH_USB_CDC_ACM_STATUS_OK;
}

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_line_coding_validate(
    const bh_usb_cdc_acm_line_coding_t *lc)
{
    if (lc == NULL) {
        return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    }
    if (lc->bCharFormat > BH_USB_CDC_ACM_STOP_2) {
        return BH_USB_CDC_ACM_ERR_LINE_CODING;
    }
    if (lc->bParityType > BH_USB_CDC_ACM_PARITY_SPACE) {
        return BH_USB_CDC_ACM_ERR_LINE_CODING;
    }
    if (lc->bDataBits != 5u && lc->bDataBits != 6u && lc->bDataBits != 7u &&
        lc->bDataBits != 8u && lc->bDataBits != 16u) {
        return BH_USB_CDC_ACM_ERR_LINE_CODING;
    }
    return BH_USB_CDC_ACM_STATUS_OK;
}

bh_usb_desc_status_t bh_usb_cdc_acm_parse_functional_desc(
    const uint8_t *buf, size_t len, uint8_t *out_type, uint8_t *out_subtype,
    uint8_t **out_payload, size_t *out_payload_len)
{
    if (buf == NULL || out_type == NULL || out_subtype == NULL ||
        out_payload == NULL || out_payload_len == NULL) {
        return BH_USB_DESC_ERR_INVALID_ARGUMENT;
    }
    if (len < 2u) {
        return BH_USB_DESC_ERR_TRUNCATED;
    }
    uint8_t bLength = buf[0];
    if (bLength < 2u || (size_t)bLength > len) {
        return BH_USB_DESC_ERR_INVALID_LENGTH;
    }
    if (buf[1] != BH_USB_CDC_ACM_DESC_TYPE_CS_INTERFACE) {
        return BH_USB_DESC_ERR_INVALID_TYPE;
    }
    *out_type = buf[2];
    *out_subtype = (bLength >= 4u) ? buf[3] : 0u;
    *out_payload = (bLength >= 4u) ? (uint8_t *)(buf + 4u) : NULL;
    *out_payload_len = (bLength >= 4u) ? (size_t)(bLength - 4u) : 0u;
    return BH_USB_DESC_OK;
}

/* --- Control request setup builders --- */

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_make_set_line_coding_setup(
    uint8_t interface_number, bh_usb_setup_packet_t *out)
{
    if (interface_number > 31u || out == NULL) {
        return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    }
    out->bmRequestType = BH_USB_CDC_ACM_REQ_TYPE_OUT;
    out->bRequest = BH_USB_CDC_ACM_REQ_SET_LINE_CODING;
    out->wValue = 0u;
    out->wIndex = (uint16_t)interface_number;
    out->wLength = BH_USB_CDC_ACM_LINE_CODING_SIZE;
    return BH_USB_CDC_ACM_STATUS_OK;
}

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_make_get_line_coding_setup(
    uint8_t interface_number, bh_usb_setup_packet_t *out)
{
    if (interface_number > 31u || out == NULL) {
        return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    }
    out->bmRequestType = BH_USB_CDC_ACM_REQ_TYPE_IN;
    out->bRequest = BH_USB_CDC_ACM_REQ_GET_LINE_CODING;
    out->wValue = 0u;
    out->wIndex = (uint16_t)interface_number;
    out->wLength = BH_USB_CDC_ACM_LINE_CODING_SIZE;
    return BH_USB_CDC_ACM_STATUS_OK;
}

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_make_set_control_line_state_setup(
    uint8_t interface_number, uint16_t control_line_state, bh_usb_setup_packet_t *out)
{
    if (interface_number > 31u || out == NULL) {
        return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    }
    out->bmRequestType = BH_USB_CDC_ACM_REQ_TYPE_OUT;
    out->bRequest = BH_USB_CDC_ACM_REQ_SET_CONTROL_LINE_STATE;
    out->wValue = control_line_state;
    out->wIndex = (uint16_t)interface_number;
    out->wLength = 0u;
    return BH_USB_CDC_ACM_STATUS_OK;
}

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_make_send_break_setup(
    uint8_t interface_number, uint16_t duration_ms, bh_usb_setup_packet_t *out)
{
    if (interface_number > 31u || out == NULL) {
        return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    }
    out->bmRequestType = BH_USB_CDC_ACM_REQ_TYPE_OUT;
    out->bRequest = BH_USB_CDC_ACM_REQ_SEND_BREAK;
    out->wValue = duration_ms;
    out->wIndex = (uint16_t)interface_number;
    out->wLength = 0u;
    return BH_USB_CDC_ACM_STATUS_OK;
}

/* --- Endpoint validation --- */

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_validate_bulk_endpoint(
    const bh_usb_endpoint_desc_t *ep)
{
    if (ep == NULL) {
        return BH_USB_CDC_ACM_ERR_INVALID_ENDPOINT;
    }
    if (ep->transfer_type != BH_USB_TRANSFER_BULK) {
        return BH_USB_CDC_ACM_ERR_INVALID_ENDPOINT;
    }
    if (ep->endpoint_number == 0u) {
        return BH_USB_CDC_ACM_ERR_INVALID_ENDPOINT;
    }
    if (ep->max_packet_size == 0u || ep->max_packet_size > 512u) {
        return BH_USB_CDC_ACM_ERR_INVALID_ENDPOINT;
    }
    /* Bulk endpoints have bInterval == 0. */
    if (ep->bInterval != 0u) {
        return BH_USB_CDC_ACM_ERR_INVALID_ENDPOINT;
    }
    return BH_USB_CDC_ACM_STATUS_OK;
}

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_validate_interrupt_endpoint(
    const bh_usb_endpoint_desc_t *ep)
{
    if (ep == NULL) {
        return BH_USB_CDC_ACM_ERR_INVALID_ENDPOINT;
    }
    if (ep->transfer_type != BH_USB_TRANSFER_INTERRUPT) {
        return BH_USB_CDC_ACM_ERR_INVALID_ENDPOINT;
    }
    if (ep->endpoint_number == 0u) {
        return BH_USB_CDC_ACM_ERR_INVALID_ENDPOINT;
    }
    if (ep->max_packet_size == 0u || ep->max_packet_size > 64u) {
        return BH_USB_CDC_ACM_ERR_INVALID_ENDPOINT;
    }
    if (ep->bInterval == 0u) {
        return BH_USB_CDC_ACM_ERR_INVALID_ENDPOINT;
    }
    return BH_USB_CDC_ACM_STATUS_OK;
}

/* --- Serial state notification parsing --- */

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_parse_serial_state_notification(
    const uint8_t *data, size_t len, uint8_t interface_number,
    uint16_t *out_state)
{
    if (data == NULL || out_state == NULL) {
        return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    }
    if (len < BH_USB_CDC_ACM_SERIAL_STATE_TOTAL_SIZE) {
        return BH_USB_CDC_ACM_ERR_BAD_NOTIFICATION;
    }
    /* Validate notification header. */
    if (data[0] != BH_USB_CDC_ACM_REQ_TYPE_IN) {
        return BH_USB_CDC_ACM_ERR_BAD_NOTIFICATION;
    }
    if (data[1] != BH_USB_CDC_ACM_NOTIFY_SERIAL_STATE) {
        return BH_USB_CDC_ACM_ERR_BAD_NOTIFICATION;
    }
    /* wValue must be 0. */
    if (bh_usb_cdc_acm_read_le16(data + 2) != 0u) {
        return BH_USB_CDC_ACM_ERR_BAD_NOTIFICATION;
    }
    /* wIndex must match interface number. */
    if (bh_usb_cdc_acm_read_le16(data + 4) != (uint16_t)interface_number) {
        return BH_USB_CDC_ACM_ERR_BAD_NOTIFICATION;
    }
    /* wLength must be 2. */
    if (bh_usb_cdc_acm_read_le16(data + 6) != BH_USB_CDC_ACM_SERIAL_STATE_DATA_SIZE) {
        return BH_USB_CDC_ACM_ERR_BAD_NOTIFICATION;
    }
    /* Parse the 2-byte state. */
    *out_state = bh_usb_cdc_acm_read_le16(data + 8);
    /* Validate reserved bits (bits 7..15 must be 0 per spec). */
    if (*out_state & 0xFF80u) {
        return BH_USB_CDC_ACM_ERR_BAD_NOTIFICATION;
    }
    return BH_USB_CDC_ACM_STATUS_OK;
}

/* --- Interface discovery (simplified) --- */

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_find_interface(
    const uint8_t *config_buf, size_t len,
    uint8_t *out_control_iface, uint8_t *out_data_iface,
    bh_usb_endpoint_desc_t *out_bulk_in,
    bh_usb_endpoint_desc_t *out_bulk_out,
    bh_usb_endpoint_desc_t *out_interrupt_in)
{
    if (config_buf == NULL || out_control_iface == NULL || out_data_iface == NULL ||
        out_bulk_in == NULL || out_bulk_out == NULL) {
        return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    }

    bh_usb_desc_status_t dstatus;
    bh_usb_config_desc_t cfg;
    dstatus = bh_usb_parse_config_desc(config_buf, len, &cfg);
    if (dstatus != BH_USB_DESC_OK) {
        return BH_USB_CDC_ACM_ERR_DESCRIPTOR;
    }
    dstatus = bh_usb_validate_configuration(config_buf, len, NULL);
    if (dstatus != BH_USB_DESC_OK) {
        return BH_USB_CDC_ACM_ERR_DESCRIPTOR;
    }

    bh_usb_descriptor_iter_t iter;
    bh_usb_descriptor_view_t view;
    dstatus = bh_usb_descriptor_iter_init(&iter, config_buf, cfg.wTotalLength);
    if (dstatus != BH_USB_DESC_OK) {
        return BH_USB_CDC_ACM_ERR_DESCRIPTOR;
    }

    uint8_t found_control = 0u;
    uint8_t found_data = 0u;
    uint8_t current_iface = 0u;
    bool in_control = false;
    bool in_data = false;

    for (;;) {
        dstatus = bh_usb_descriptor_iter_next(&iter, &view);
        if (dstatus == BH_USB_DESC_END) break;
        if (dstatus != BH_USB_DESC_OK) {
            return BH_USB_CDC_ACM_ERR_DESCRIPTOR;
        }

        if (view.bDescriptorType == BH_USB_DESC_TYPE_INTERFACE) {
            bh_usb_interface_desc_t intf;
            dstatus = bh_usb_parse_interface_desc(view.raw, view.raw_length, &intf);
            if (dstatus != BH_USB_DESC_OK) {
                return BH_USB_CDC_ACM_ERR_DESCRIPTOR;
            }
            current_iface = intf.bInterfaceNumber;
            if (intf.bInterfaceClass == BH_USB_CDC_ACM_CLASS_CDC &&
                intf.bInterfaceSubClass == BH_USB_CDC_ACM_SUBCLASS_ACM &&
                intf.bInterfaceProtocol != BH_USB_CDC_ACM_PROTOCOL_NONE) {
                return BH_USB_CDC_ACM_ERR_UNSUPPORTED_PROTOCOL;
            }
            in_control = (intf.bInterfaceClass == BH_USB_CDC_ACM_CLASS_CDC &&
                          intf.bInterfaceSubClass == BH_USB_CDC_ACM_SUBCLASS_ACM);
            in_data = (intf.bInterfaceClass == BH_USB_CDC_ACM_CLASS_DATA &&
                       intf.bInterfaceSubClass == BH_USB_CDC_ACM_SUBCLASS_DATA);
            if (in_control && !found_control) {
                found_control = 1u;
                *out_control_iface = current_iface;
            }
            if (in_data && !found_data) {
                found_data = 1u;
                *out_data_iface = current_iface;
            }
        } else if (view.bDescriptorType == BH_USB_DESC_TYPE_ENDPOINT) {
            bh_usb_endpoint_desc_t ep;
            dstatus = bh_usb_parse_endpoint_desc(view.raw, view.raw_length, &ep);
            if (dstatus != BH_USB_DESC_OK) {
                return BH_USB_CDC_ACM_ERR_DESCRIPTOR;
            }
            if (in_data && ep.transfer_type == BH_USB_TRANSFER_BULK) {
                if (ep.is_in) {
                    if (out_bulk_in->bEndpointAddress == 0u) {
                        *out_bulk_in = ep;
                    }
                } else {
                    if (out_bulk_out->bEndpointAddress == 0u) {
                        *out_bulk_out = ep;
                    }
                }
            }
            if (in_control && ep.transfer_type == BH_USB_TRANSFER_INTERRUPT && ep.is_in) {
                if (out_interrupt_in != NULL && out_interrupt_in->bEndpointAddress == 0u) {
                    *out_interrupt_in = ep;
                }
            }
        }
        /* Functional descriptors (type 0x24) are skipped but not rejected. */
    }

    if (!found_control) {
        return BH_USB_CDC_ACM_ERR_NO_INTERFACE;
    }
    if (!found_data) {
        return BH_USB_CDC_ACM_ERR_NO_INTERFACE;
    }
    if (out_bulk_in->bEndpointAddress == 0u || out_bulk_out->bEndpointAddress == 0u) {
        return BH_USB_CDC_ACM_ERR_INVALID_ENDPOINT;
    }

    return BH_USB_CDC_ACM_STATUS_OK;
}
