// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_CLASS_DRIVER_H
#define BHARAT_DRIVER_USB_CLASS_DRIVER_H

#include "usb_transport.h"
#include "usb_device.h"
#include "usb_interface.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef BH_USB_CLASSDRV_MAX
#define BH_USB_CLASSDRV_MAX 16u
#endif

typedef struct bh_usb_class_driver bh_usb_class_driver_t;

typedef bh_usb_status_t (*bh_usb_classdrv_probe_fn)(void *ctx,
                                                    bh_usb_device_t *dev,
                                                    uint8_t interface_index,
                                                    void **out_instance);
typedef void (*bh_usb_classdrv_remove_fn)(void *ctx, void *instance);

typedef struct {
    int8_t match_class;      /* -1 = any */
    int8_t match_subclass;   /* -1 = any */
    int8_t match_protocol;   /* -1 = any */
    const char *name;
    bh_usb_classdrv_probe_fn probe;
    bh_usb_classdrv_remove_fn remove;
    void *ctx;
} bh_usb_classdrv_registration_t;

typedef struct {
    uint8_t count;
    bh_usb_classdrv_registration_t drivers[BH_USB_CLASSDRV_MAX];
} bh_usb_classdrv_registry_t;

typedef struct {
    uint8_t interface_index;
    int32_t driver_slot;
    void *instance;
    bool active;
} bh_usb_classdrv_binding_t;

#define BH_USB_CLASSDRV_MAX_BINDINGS 64u

typedef struct {
    uint8_t count;
    bh_usb_classdrv_binding_t bindings[BH_USB_CLASSDRV_MAX_BINDINGS];
} bh_usb_classdrv_binding_list_t;

bh_usb_status_t bh_usb_classdrv_registry_init(bh_usb_classdrv_registry_t *reg);

bh_usb_status_t bh_usb_classdrv_register(bh_usb_classdrv_registry_t *reg,
                                        const bh_usb_classdrv_registration_t *info);

bh_usb_status_t bh_usb_classdrv_bind_device(bh_usb_classdrv_registry_t *reg,
                                           bh_usb_device_t *dev,
                                           bh_usb_interface_manager_t *mgr,
                                           bh_usb_classdrv_binding_list_t *bindings);

bh_usb_status_t bh_usb_classdrv_unbind_device(bh_usb_classdrv_registry_t *reg,
                                             bh_usb_device_t *dev,
                                             bh_usb_classdrv_binding_list_t *bindings);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_CLASS_DRIVER_H */