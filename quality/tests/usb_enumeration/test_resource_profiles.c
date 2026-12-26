// SPDX-License-Identifier: MIT
/* BH-USB-002R Task 1.8: compile-time resource profiles. */
#include <assert.h>
#include <stdio.h>
#include "usb_virtual_hcd.h"

#ifndef BH_EXPECT_MAX_DEVICES
#error "Profile test needs BH_EXPECT_MAX_DEVICES"
#endif
#ifndef BH_EXPECT_MAX_INTERFACES
#error "Profile test needs BH_EXPECT_MAX_INTERFACES"
#endif
#ifndef BH_EXPECT_CONFIG_BUF_SIZE
#error "Profile test needs BH_EXPECT_CONFIG_BUF_SIZE"
#endif

_Static_assert(BH_USB_ENUM_MAX_DEVICES == BH_EXPECT_MAX_DEVICES, "device profile limit");
_Static_assert(BH_USB_ENUM_MAX_INTERFACES == BH_EXPECT_MAX_INTERFACES, "interface profile limit");
_Static_assert(BH_USB_ENUM_CONFIG_BUF_SIZE == BH_EXPECT_CONFIG_BUF_SIZE, "scratch profile limit");

static const uint8_t k_dev[] = {
    18, 0x01, 0x00, 0x02, 0x00, 0x00, 0x00, 64,
    0x34, 0x12, 0x01, 0x00, 0x00, 0x01, 0, 0, 0, 1
};
static const uint8_t k_cfg[] = {
    9, 0x02, 25, 0, 1, 1, 0, 0x80, 50,
    9, 0x04, 0, 0, 1, 0x08, 0x06, 0x50, 0,
    7, 0x05, 0x81, 0x02, 64, 0, 0
};
/* Header claims 300 bytes; fails BH_USB_ERR_LIMIT if scratch < 300. */
static const uint8_t k_big_cfg[] = {
    9, 0x02, 0x2C, 0x01, 1, 1, 0, 0x80, 50
};

int main(void)
{
    printf("profile: devices=%u interfaces=%u scratch=%u sizeof_device=%zu sizeof_enumerator=%zu sizeof_pool=%zu\n",
           (unsigned)BH_USB_ENUM_MAX_DEVICES,
           (unsigned)BH_USB_ENUM_MAX_INTERFACES,
           (unsigned)BH_USB_ENUM_CONFIG_BUF_SIZE,
           sizeof(bh_usb_device_t), sizeof(bh_usb_enumerator_t),
           sizeof(bh_usb_address_pool_t));

    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;

    /* Normal single-device enumeration works within all profiles. */
    bh_usb_vhcd_init(&hcd);
    bh_usb_vdev_init(&vdev, BH_USB_SPEED_FULL, k_dev, sizeof(k_dev));
    assert(bh_usb_vdev_add_config(&vdev, k_cfg, sizeof(k_cfg), 1u) == BH_USB_OK);
    assert(bh_usb_enum_init(&en, NULL, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(2000000), 400u);
    const bh_usb_device_t *d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_CONFIGURED);

    /* Configuring beyond the device slot limit fails explicitly. */
    if (BH_USB_ENUM_MAX_DEVICES < BH_USB_VHCD_MAX_PORTS) {
        bh_usb_vhcd_t hcd2;
        bh_usb_enumerator_t en2;
        bh_usb_vdev_t vdevs[BH_USB_ENUM_MAX_DEVICES + 1u];
        bh_usb_vhcd_init(&hcd2);
        assert(bh_usb_enum_init(&en2, NULL, &hcd2.transport_ops, &hcd2,
                                &hcd2.clock_ops, &hcd2) == BH_USB_OK);
        for (uint32_t i = 0u; i <= (uint32_t)BH_USB_ENUM_MAX_DEVICES; i++) {
            bh_usb_vdev_init(&vdevs[i], BH_USB_SPEED_FULL, k_dev, sizeof(k_dev));
            assert(bh_usb_vdev_add_config(&vdevs[i], k_cfg, sizeof(k_cfg), 1u) == BH_USB_OK);
            bh_usb_status_t st = bh_usb_vhcd_attach(&hcd2, &en2, i, &vdevs[i]);
            if (i < (uint32_t)BH_USB_ENUM_MAX_DEVICES) {
                assert(st == BH_USB_OK);
            } else {
                assert(st == BH_USB_ERR_NO_SPACE);
            }
        }
    }

    /* Oversized configuration: explicit LIMIT error when it exceeds scratch. */
    bh_usb_vhcd_t hcd3;
    bh_usb_enumerator_t en3;
    bh_usb_vdev_t vdev3;
    bh_usb_vhcd_init(&hcd3);
    bh_usb_vdev_init(&vdev3, BH_USB_SPEED_FULL, k_dev, sizeof(k_dev));
    assert(bh_usb_vdev_add_config(&vdev3, k_big_cfg, sizeof(k_big_cfg), 1u) == BH_USB_OK);
    assert(bh_usb_enum_init(&en3, NULL, &hcd3.transport_ops, &hcd3,
                            &hcd3.clock_ops, &hcd3) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd3, &en3, 0u, &vdev3) == BH_USB_OK);
    bh_usb_vhcd_run_until_settled(&hcd3, &en3, UINT64_C(2000000), 400u);
    d = bh_usb_enum_get_device(&en3, 0u);
    assert(d && d->state == BH_USB_DEV_FAILED);
    if (BH_USB_ENUM_CONFIG_BUF_SIZE < 300) {
        assert(d->last_error == BH_USB_ERR_LIMIT);
        assert(d->fail_reason == BH_USB_FAIL_REASON_RESOURCE_LIMIT);
    } else {
        assert(d->last_error == BH_USB_ERR_DESCRIPTOR);
    }

    printf("PASS: test_resource_profiles\n");
    return 0;
}
