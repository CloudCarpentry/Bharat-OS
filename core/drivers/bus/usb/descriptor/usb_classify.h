// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_CLASSIFY_H
#define BHARAT_DRIVER_USB_CLASSIFY_H

/*
 * USB interface category identification (USB 2.0 Table 9-7 and class
 * specifications).
 *
 * IMPORTANT: classification is descriptive only. It does not grant any
 * permission, capability, or device access. `class_driver_implemented` is
 * always false in this milestone: no HID, mass-storage, CDC, audio, video or
 * hub driver is present. Callers must not treat a category as a driver match.
 */

#include "usb_descriptor.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BH_USB_CLASS_CATEGORY_UNKNOWN = 0,
    BH_USB_CLASS_CATEGORY_HID,
    BH_USB_CLASS_CATEGORY_MASS_STORAGE,
    BH_USB_CLASS_CATEGORY_CDC,
    BH_USB_CLASS_CATEGORY_AUDIO,
    BH_USB_CLASS_CATEGORY_VIDEO,
    BH_USB_CLASS_CATEGORY_HUB,
    BH_USB_CLASS_CATEGORY_VENDOR_SPECIFIC,
    BH_USB_CLASS_CATEGORY_OTHER
} bh_usb_class_category_t;

typedef struct {
    bh_usb_class_category_t category;
    uint8_t class_code;
    uint8_t subclass_code;
    uint8_t protocol_code;
    bool class_driver_implemented; /* always false in this milestone */
    bool needs_dedicated_driver;   /* vendor-specific or unrecognized class */
    const char *name;              /* static read-only string */
} bh_usb_class_info_t;

/*
 * Classify one USB class triple (class, subclass, protocol).
 * Class code 0x00 means "defined at interface level" and maps to OTHER.
 */
bh_usb_desc_status_t bh_usb_classify(uint8_t class_code, uint8_t subclass_code,
                                     uint8_t protocol_code, bh_usb_class_info_t *out);

/*
 * Classify a parsed device descriptor using bDeviceClass/SubClass/Protocol.
 * When bDeviceClass is 0x00 the device is interface-defined (OTHER).
 */
bh_usb_desc_status_t bh_usb_classify_device(const bh_usb_device_desc_t *device,
                                            bh_usb_class_info_t *out);

/* Classify a parsed interface descriptor using its interface class triple. */
bh_usb_desc_status_t bh_usb_classify_interface(const bh_usb_interface_desc_t *interface_desc,
                                               bh_usb_class_info_t *out);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_CLASSIFY_H */
