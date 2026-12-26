// SPDX-License-Identifier: MIT
#include "usb_classify.h"

bh_usb_desc_status_t bh_usb_classify(uint8_t class_code, uint8_t subclass_code,
                                     uint8_t protocol_code, bh_usb_class_info_t *out)
{
    if (out == NULL) {
        return BH_USB_DESC_ERR_INVALID_ARGUMENT;
    }

    out->class_code = class_code;
    out->subclass_code = subclass_code;
    out->protocol_code = protocol_code;
    /* No USB class driver is implemented in this milestone. */
    out->class_driver_implemented = false;
    out->needs_dedicated_driver = false;

    switch (class_code) {
    case BH_USB_CLASS_AUDIO:
        out->category = BH_USB_CLASS_CATEGORY_AUDIO;
        out->name = "audio";
        break;
    case BH_USB_CLASS_CDC:
        out->category = BH_USB_CLASS_CATEGORY_CDC;
        out->name = "CDC";
        break;
    case BH_USB_CLASS_HID:
        out->category = BH_USB_CLASS_CATEGORY_HID;
        out->name = "HID";
        break;
    case BH_USB_CLASS_MASS_STORAGE:
        out->category = BH_USB_CLASS_CATEGORY_MASS_STORAGE;
        out->name = "mass storage";
        break;
    case BH_USB_CLASS_HUB:
        out->category = BH_USB_CLASS_CATEGORY_HUB;
        out->name = "hub";
        break;
    case BH_USB_CLASS_VIDEO:
        out->category = BH_USB_CLASS_CATEGORY_VIDEO;
        out->name = "video";
        break;
    case BH_USB_CLASS_VENDOR_SPECIFIC:
        out->category = BH_USB_CLASS_CATEGORY_VENDOR_SPECIFIC;
        out->needs_dedicated_driver = true;
        out->name = "vendor-specific";
        break;
    case BH_USB_CLASS_INTERFACE_DEFINED:
        out->category = BH_USB_CLASS_CATEGORY_OTHER;
        out->name = "interface-defined";
        break;
    default:
        out->category = BH_USB_CLASS_CATEGORY_UNKNOWN;
        out->needs_dedicated_driver = true;
        out->name = "unknown";
        break;
    }
    return BH_USB_DESC_OK;
}

bh_usb_desc_status_t bh_usb_classify_device(const bh_usb_device_desc_t *device,
                                            bh_usb_class_info_t *out)
{
    if (device == NULL || out == NULL) {
        return BH_USB_DESC_ERR_INVALID_ARGUMENT;
    }
    return bh_usb_classify(device->bDeviceClass, device->bDeviceSubClass,
                           device->bDeviceProtocol, out);
}

bh_usb_desc_status_t bh_usb_classify_interface(const bh_usb_interface_desc_t *interface_desc,
                                               bh_usb_class_info_t *out)
{
    if (interface_desc == NULL || out == NULL) {
        return BH_USB_DESC_ERR_INVALID_ARGUMENT;
    }
    return bh_usb_classify(interface_desc->bInterfaceClass,
                           interface_desc->bInterfaceSubClass,
                           interface_desc->bInterfaceProtocol, out);
}
