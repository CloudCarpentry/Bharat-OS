// SPDX-License-Identifier: MIT
#include "usb_interface.h"
#include "usb_descriptor_iterator.h"

static void zero_bytes(void *p, size_t n)
{
    uint8_t *q = (uint8_t *)p;
    for (size_t i = 0u; i < n; i++) q[i] = 0u;
}

bh_usb_status_t bh_usb_iface_manager_init(bh_usb_interface_manager_t *mgr)
{
    if (!mgr) return BH_USB_ERR_INVALID_ARG;
    zero_bytes(mgr, sizeof(*mgr));
    mgr->valid = false;
    return BH_USB_OK;
}

static bh_usb_iface_t *find_or_create_iface(bh_usb_interface_manager_t *mgr,
                                            uint8_t ifnum)
{
    for (uint8_t i = 0u; i < mgr->interface_count; i++) {
        if (mgr->interfaces[i].interface_number == ifnum) {
            return &mgr->interfaces[i];
        }
    }
    if (mgr->interface_count >= BH_USB_IFACE_MAX_INTERFACES) {
        return NULL;
    }
    bh_usb_iface_t *iface = &mgr->interfaces[mgr->interface_count++];
    zero_bytes(iface, sizeof(*iface));
    iface->interface_number = ifnum;
    iface->selected_alt = 0u;
    iface->claimed = false;
    iface->claimed_by = -1;
    iface->has_iad = false;
    iface->alt_count = 0u;
    return iface;
}

bh_usb_status_t bh_usb_iface_manager_parse_config(bh_usb_interface_manager_t *mgr,
                                                  const uint8_t *buf, size_t len)
{
    if (!mgr || !buf || len < BH_USB_DESC_CONFIGURATION_SIZE) {
        return BH_USB_ERR_INVALID_ARG;
    }
    bh_usb_iface_manager_init(mgr);

    bh_usb_config_desc_t cfg;
    if (bh_usb_parse_config_desc(buf, len, &cfg) != BH_USB_DESC_OK) {
        return BH_USB_ERR_DESCRIPTOR;
    }
    if (len < cfg.wTotalLength) {
        return BH_USB_ERR_DESCRIPTOR;
    }

    bh_usb_descriptor_iter_t iter;
    if (bh_usb_descriptor_iter_init(&iter, buf, cfg.wTotalLength) != BH_USB_DESC_OK) {
        return BH_USB_ERR_DESCRIPTOR;
    }

    bh_usb_descriptor_view_t view;
    bh_usb_desc_status_t st;
    bh_usb_iface_setting_t *current_setting = NULL;
    uint8_t current_alt = 0u;

    /* First pass: collect IADs. */
    /* We'll associate during second pass; store all IADs now. */
    /* Simple single pass: handle IAD when encountered, applying to future interfaces. */
    bh_usb_interface_association_desc_t pending_iad;
    bool has_pending_iad = false;
    uint8_t pending_iad_first = 0u;
    uint8_t pending_iad_count = 0u;

    while ((st = bh_usb_descriptor_iter_next(&iter, &view)) == BH_USB_DESC_OK) {
        if (view.bDescriptorType == BH_USB_DESC_TYPE_INTERFACE_ASSOCIATION) {
            bh_usb_interface_association_desc_t iad;
            if (bh_usb_parse_iad_desc(view.raw, view.raw_length, &iad) != BH_USB_DESC_OK) {
                return BH_USB_ERR_DESCRIPTOR;
            }
            if (mgr->iad_count >= BH_USB_IFACE_MAX_IAD) {
                return BH_USB_ERR_LIMIT;
            }
            mgr->iads[mgr->iad_count++] = iad;
            pending_iad = iad;
            has_pending_iad = true;
            pending_iad_first = iad.bFirstInterface;
            pending_iad_count = iad.bInterfaceCount;
            continue;
        }
        if (view.bDescriptorType != BH_USB_DESC_TYPE_INTERFACE) {
            /* Endpoint handling: attach to current setting. */
            if (view.bDescriptorType == BH_USB_DESC_TYPE_ENDPOINT && current_setting) {
                if (current_setting->endpoint_count >= BH_USB_IFACE_MAX_ENDPOINTS) {
                    return BH_USB_ERR_LIMIT;
                }
                bh_usb_endpoint_desc_t ep;
                if (bh_usb_parse_endpoint_desc(view.raw, view.raw_length, &ep) != BH_USB_DESC_OK) {
                    return BH_USB_ERR_DESCRIPTOR;
                }
                current_setting->endpoints[current_setting->endpoint_count++] = ep;
            }
            continue;
        }

        /* Interface descriptor. */
        bh_usb_interface_desc_t idesc;
        if (bh_usb_parse_interface_desc(view.raw, view.raw_length, &idesc) != BH_USB_DESC_OK) {
            return BH_USB_ERR_DESCRIPTOR;
        }

        bh_usb_iface_t *iface = find_or_create_iface(mgr, idesc.bInterfaceNumber);
        if (!iface) return BH_USB_ERR_LIMIT;

        if (iface->alt_count >= BH_USB_IFACE_MAX_ALT) {
            return BH_USB_ERR_LIMIT;
        }
        bh_usb_iface_setting_t *setting = &iface->alts[iface->alt_count++];
        zero_bytes(setting, sizeof(*setting));
        setting->desc = idesc;
        setting->endpoint_count = 0u;
        if (bh_usb_classify_interface(&idesc, &setting->class_info) != BH_USB_DESC_OK) {
            /* classification failure non-fatal? treat as error */
            return BH_USB_ERR_DESCRIPTOR;
        }

        /* IAD association: if pending IAD covers this interface. */
        if (has_pending_iad && idesc.bInterfaceNumber >= pending_iad_first &&
            idesc.bInterfaceNumber < (uint8_t)(pending_iad_first + pending_iad_count)) {
            iface->has_iad = true;
            iface->iad = pending_iad;
        }

        /* select default alt 0 if this is alt 0 */
        if (idesc.bAlternateSetting == 0u && iface->selected_alt == 0u) {
            iface->selected_alt = 0u;
        }

        current_setting = setting;
        current_alt = idesc.bAlternateSetting;
        (void)current_alt;
    }
    if (st != BH_USB_DESC_END) {
        return BH_USB_ERR_DESCRIPTOR;
    }

    /* Set selected_alt to first alt (0) for each interface. */
    for (uint8_t i = 0u; i < mgr->interface_count; i++) {
        mgr->interfaces[i].selected_alt = 0u;
    }

    mgr->valid = true;
    return BH_USB_OK;
}

bh_usb_iface_t *bh_usb_iface_manager_find(bh_usb_interface_manager_t *mgr,
                                         uint8_t interface_number)
{
    if (!mgr) return NULL;
    for (uint8_t i = 0u; i < mgr->interface_count; i++) {
        if (mgr->interfaces[i].interface_number == interface_number) {
            return &mgr->interfaces[i];
        }
    }
    return NULL;
}

const bh_usb_iface_t *bh_usb_iface_manager_find_const(const bh_usb_interface_manager_t *mgr,
                                                      uint8_t interface_number)
{
    if (!mgr) return NULL;
    for (uint8_t i = 0u; i < mgr->interface_count; i++) {
        if (mgr->interfaces[i].interface_number == interface_number) {
            return &mgr->interfaces[i];
        }
    }
    return NULL;
}

bh_usb_status_t bh_usb_iface_manager_select_alt(bh_usb_interface_manager_t *mgr,
                                                uint8_t interface_number,
                                                uint8_t alt_setting)
{
    if (!mgr || !mgr->valid) return BH_USB_ERR_BAD_STATE;
    bh_usb_iface_t *iface = bh_usb_iface_manager_find(mgr, interface_number);
    if (!iface) return BH_USB_ERR_NO_DEVICE;
    for (uint8_t a = 0u; a < iface->alt_count; a++) {
        if (iface->alts[a].desc.bAlternateSetting == alt_setting) {
            iface->selected_alt = a;
            return BH_USB_OK;
        }
    }
    return BH_USB_ERR_INVALID_ARG;
}

bh_usb_status_t bh_usb_iface_manager_claim(bh_usb_interface_manager_t *mgr,
                                          uint8_t interface_number,
                                          int32_t owner)
{
    if (!mgr || !mgr->valid) return BH_USB_ERR_BAD_STATE;
    bh_usb_iface_t *iface = bh_usb_iface_manager_find(mgr, interface_number);
    if (!iface) return BH_USB_ERR_NO_DEVICE;
    if (iface->claimed && iface->claimed_by != owner) {
        return BH_USB_ERR_BUSY;
    }
    iface->claimed = true;
    iface->claimed_by = owner;
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_iface_manager_release(bh_usb_interface_manager_t *mgr,
                                            uint8_t interface_number,
                                            int32_t owner)
{
    if (!mgr || !mgr->valid) return BH_USB_ERR_BAD_STATE;
    bh_usb_iface_t *iface = bh_usb_iface_manager_find(mgr, interface_number);
    if (!iface) return BH_USB_ERR_NO_DEVICE;
    if (iface->claimed && iface->claimed_by != owner) {
        return BH_USB_ERR_BUSY;
    }
    iface->claimed = false;
    iface->claimed_by = -1;
    return BH_USB_OK;
}

bool bh_usb_iface_manager_endpoint_owned(const bh_usb_interface_manager_t *mgr,
                                        uint8_t interface_number,
                                        uint8_t endpoint_address)
{
    if (!mgr || !mgr->valid) return false;
    const bh_usb_iface_t *iface = bh_usb_iface_manager_find_const(mgr, interface_number);
    if (!iface) return false;
    uint8_t sel = iface->selected_alt;
    if (sel >= iface->alt_count) return false;
    const bh_usb_iface_setting_t *s = &iface->alts[sel];
    for (uint8_t e = 0u; e < s->endpoint_count; e++) {
        if (s->endpoints[e].bEndpointAddress == endpoint_address) {
            return true;
        }
    }
    return false;
}