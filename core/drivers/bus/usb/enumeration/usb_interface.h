// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_INTERFACE_H
#define BHARAT_DRIVER_USB_INTERFACE_H

#include "usb_transport.h"
#include "usb_descriptor.h"
#include "usb_classify.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef BH_USB_IFACE_MAX_INTERFACES
#define BH_USB_IFACE_MAX_INTERFACES 16u
#endif
#ifndef BH_USB_IFACE_MAX_ALT
#define BH_USB_IFACE_MAX_ALT 8u
#endif
#ifndef BH_USB_IFACE_MAX_ENDPOINTS
#define BH_USB_IFACE_MAX_ENDPOINTS 16u
#endif
#ifndef BH_USB_IFACE_MAX_IAD
#define BH_USB_IFACE_MAX_IAD 8u
#endif

typedef struct {
    bh_usb_interface_desc_t desc;
    bh_usb_class_info_t class_info;
    uint8_t endpoint_count;
    bh_usb_endpoint_desc_t endpoints[BH_USB_IFACE_MAX_ENDPOINTS];
    bool endpoint_claimed[BH_USB_IFACE_MAX_ENDPOINTS];
} bh_usb_iface_setting_t;

typedef struct {
    uint8_t interface_number;
    uint8_t alt_count;
    bh_usb_iface_setting_t alts[BH_USB_IFACE_MAX_ALT];
    uint8_t selected_alt;
    bool claimed;
    int32_t claimed_by;
    bool has_iad;
    bh_usb_interface_association_desc_t iad;
} bh_usb_iface_t;

typedef struct {
    uint8_t interface_count;
    bh_usb_iface_t interfaces[BH_USB_IFACE_MAX_INTERFACES];
    uint8_t iad_count;
    bh_usb_interface_association_desc_t iads[BH_USB_IFACE_MAX_IAD];
    bool valid;
} bh_usb_interface_manager_t;

bh_usb_status_t bh_usb_iface_manager_init(bh_usb_interface_manager_t *mgr);

bh_usb_status_t bh_usb_iface_manager_parse_config(bh_usb_interface_manager_t *mgr,
                                                  const uint8_t *buf, size_t len);

bh_usb_iface_t *bh_usb_iface_manager_find(bh_usb_interface_manager_t *mgr,
                                         uint8_t interface_number);

const bh_usb_iface_t *bh_usb_iface_manager_find_const(const bh_usb_interface_manager_t *mgr,
                                                      uint8_t interface_number);

bh_usb_status_t bh_usb_iface_manager_select_alt(bh_usb_interface_manager_t *mgr,
                                                uint8_t interface_number,
                                                uint8_t alt_setting);

bh_usb_status_t bh_usb_iface_manager_claim(bh_usb_interface_manager_t *mgr,
                                          uint8_t interface_number,
                                          int32_t owner);

bh_usb_status_t bh_usb_iface_manager_release(bh_usb_interface_manager_t *mgr,
                                            uint8_t interface_number,
                                            int32_t owner);

bool bh_usb_iface_manager_endpoint_owned(const bh_usb_interface_manager_t *mgr,
                                        uint8_t interface_number,
                                        uint8_t endpoint_address);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_INTERFACE_H */