// SPDX-License-Identifier: MIT
#include "usb_class_driver.h"

static void zero_bytes(void *p, size_t n)
{
    uint8_t *q = (uint8_t *)p;
    for (size_t i = 0u; i < n; i++) q[i] = 0u;
}

bh_usb_status_t bh_usb_classdrv_registry_init(bh_usb_classdrv_registry_t *reg)
{
    if (!reg) return BH_USB_ERR_INVALID_ARG;
    zero_bytes(reg, sizeof(*reg));
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_classdrv_register(bh_usb_classdrv_registry_t *reg,
                                        const bh_usb_classdrv_registration_t *info)
{
    if (!reg || !info || !info->probe) return BH_USB_ERR_INVALID_ARG;
    if (reg->count >= BH_USB_CLASSDRV_MAX) return BH_USB_ERR_NO_SPACE;
    reg->drivers[reg->count++] = *info;
    return BH_USB_OK;
}

static bool match(const bh_usb_classdrv_registration_t *drv,
                  const bh_usb_iface_setting_t *setting)
{
    if (drv->match_class >= 0 && drv->match_class != (int8_t)setting->desc.bInterfaceClass) {
        return false;
    }
    if (drv->match_subclass >= 0 && drv->match_subclass != (int8_t)setting->desc.bInterfaceSubClass) {
        return false;
    }
    if (drv->match_protocol >= 0 && drv->match_protocol != (int8_t)setting->desc.bInterfaceProtocol) {
        return false;
    }
    return true;
}

bh_usb_status_t bh_usb_classdrv_bind_device(bh_usb_classdrv_registry_t *reg,
                                           bh_usb_device_t *dev,
                                           bh_usb_interface_manager_t *mgr,
                                           bh_usb_classdrv_binding_list_t *bindings)
{
    if (!reg || !dev || !mgr || !bindings) return BH_USB_ERR_INVALID_ARG;
    if (!mgr->valid) return BH_USB_ERR_BAD_STATE;

    for (uint8_t i = 0u; i < mgr->interface_count; i++) {
        bh_usb_iface_t *iface = &mgr->interfaces[i];
        uint8_t sel = iface->selected_alt;
        if (sel >= iface->alt_count) continue;
        bh_usb_iface_setting_t *setting = &iface->alts[sel];

        /* Find a matching driver. */
        int driver_slot = -1;
        for (uint8_t d = 0u; d < reg->count; d++) {
            if (match(&reg->drivers[d], setting)) {
                driver_slot = (int)d;
                break;
            }
        }
        if (driver_slot < 0) {
            /* Unsupported class: explicit, not an error. */
            continue;
        }

        /* Claim interface. */
        if (bh_usb_iface_manager_claim(mgr, iface->interface_number, driver_slot) != BH_USB_OK) {
            continue; /* conflicting claim, skip */
        }

        void *instance = NULL;
        bh_usb_status_t st = reg->drivers[driver_slot].probe(reg->drivers[driver_slot].ctx,
                                                             dev, i, &instance);
        if (st != BH_USB_OK) {
            (void)bh_usb_iface_manager_release(mgr, iface->interface_number, driver_slot);
            /* Handle init failure: leave unbound. */
            continue;
        }

        if (bindings->count >= BH_USB_CLASSDRV_MAX_BINDINGS) {
            if (reg->drivers[driver_slot].remove) {
                reg->drivers[driver_slot].remove(reg->drivers[driver_slot].ctx, instance);
            }
            (void)bh_usb_iface_manager_release(mgr, iface->interface_number, driver_slot);
            return BH_USB_ERR_NO_SPACE;
        }
        bh_usb_classdrv_binding_t *b = &bindings->bindings[bindings->count++];
        b->interface_index = i;
        b->driver_slot = driver_slot;
        b->instance = instance;
        b->active = true;
    }
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_classdrv_unbind_device(bh_usb_classdrv_registry_t *reg,
                                             bh_usb_device_t *dev,
                                             bh_usb_classdrv_binding_list_t *bindings)
{
    if (!reg || !bindings) return BH_USB_ERR_INVALID_ARG;
    (void)dev;
    for (uint8_t i = 0u; i < bindings->count; i++) {
        bh_usb_classdrv_binding_t *b = &bindings->bindings[i];
        if (!b->active) continue;
        if (b->driver_slot >= 0 && b->driver_slot < (int)reg->count) {
            if (reg->drivers[b->driver_slot].remove) {
                reg->drivers[b->driver_slot].remove(reg->drivers[b->driver_slot].ctx, b->instance);
            }
        }
        b->active = false;
        b->instance = NULL;
    }
    bindings->count = 0u;
    return BH_USB_OK;
}