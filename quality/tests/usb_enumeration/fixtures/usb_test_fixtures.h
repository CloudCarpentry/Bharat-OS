// SPDX-License-Identifier: MIT
#ifndef BHARAT_USB_TEST_FIXTURES_H
#define BHARAT_USB_TEST_FIXTURES_H

#include "usb_virtual_device.h"

void usb_fixture_init_keyboard(bh_usb_vdev_t *vdev);
void usb_fixture_init_mouse(bh_usb_vdev_t *vdev);
void usb_fixture_init_mass_storage(bh_usb_vdev_t *vdev);
void usb_fixture_init_serial_cdc(bh_usb_vdev_t *vdev);
void usb_fixture_init_composite(bh_usb_vdev_t *vdev);
void usb_fixture_init_multi_config(bh_usb_vdev_t *vdev);

/* Invalid / malformed / speed-mismatch fixtures. */
void usb_fixture_init_bad_short_desc(bh_usb_vdev_t *vdev);
void usb_fixture_init_bad_full_desc_mps(bh_usb_vdev_t *vdev);
void usb_fixture_init_bad_usb3_version(bh_usb_vdev_t *vdev);
void usb_fixture_init_ls_with_bulk_ep(bh_usb_vdev_t *vdev);
void usb_fixture_init_hs_with_fs_bulk_ep(bh_usb_vdev_t *vdev);
void usb_fixture_init_bad_config_zero_len(bh_usb_vdev_t *vdev);
void usb_fixture_init_oversized_config(bh_usb_vdev_t *vdev);
void usb_fixture_init_truncated_config(bh_usb_vdev_t *vdev);

#endif /* BHARAT_USB_TEST_FIXTURES_H */
