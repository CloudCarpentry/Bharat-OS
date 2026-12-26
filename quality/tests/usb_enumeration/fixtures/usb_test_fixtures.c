// SPDX-License-Identifier: MIT
#include "usb_test_fixtures.h"
#include "usb_descriptor.h"

/* Low-speed HID boot keyboard (USB 1.1, MPS0=8, Interrupt IN 8B). */
static const uint8_t k_kbd_dev[] = {
    18, 0x01, 0x10, 0x01, 0x00, 0x00, 0x00, 8,
    0x34, 0x12, 0x01, 0x00, 0x00, 0x01, 1, 2, 0, 1
};
static const uint8_t k_kbd_cfg[] = {
    /* Config: total 34 bytes, 1 iface, val 1, bus-powered, 100mA */
    9, 0x02, 34, 0, 1, 1, 0, 0x80, 50,
    /* Interface 0: HID Boot Keyboard */
    9, 0x04, 0, 0, 1, 0x03, 0x01, 0x01, 0,
    /* HID class descriptor (9 bytes, skipped safely by validator) */
    9, 0x21, 0x11, 0x01, 0x00, 0x01, 0x22, 63, 0,
    /* Endpoint 0x81 IN Interrupt, 8B, interval 10ms */
    7, 0x05, 0x81, 0x03, 8, 0, 10
};

/* Full-speed HID boot mouse (USB 2.0, MPS0=16, Interrupt IN 4B). */
static const uint8_t k_mouse_dev[] = {
    18, 0x01, 0x00, 0x02, 0x00, 0x00, 0x00, 16,
    0x34, 0x12, 0x02, 0x00, 0x00, 0x01, 1, 2, 0, 1
};
static const uint8_t k_mouse_cfg[] = {
    9, 0x02, 34, 0, 1, 1, 0, 0x80, 50,
    9, 0x04, 0, 0, 1, 0x03, 0x01, 0x02, 0,
    9, 0x21, 0x11, 0x01, 0x00, 0x01, 0x22, 52, 0,
    7, 0x05, 0x81, 0x03, 4, 0, 10
};

/* High-speed Mass Storage BOT (USB 2.0, MPS0=64, Bulk IN/OUT 512B). */
static const uint8_t k_msc_dev[] = {
    18, 0x01, 0x00, 0x02, 0x00, 0x00, 0x00, 64,
    0x34, 0x12, 0x10, 0x00, 0x00, 0x02, 1, 2, 3, 1
};
static const uint8_t k_msc_cfg[] = {
    9, 0x02, 32, 0, 1, 1, 0, 0x80, 100,
    9, 0x04, 0, 0, 2, 0x08, 0x06, 0x50, 0,
    7, 0x05, 0x81, 0x02, 0x00, 0x02, 0,
    7, 0x05, 0x02, 0x02, 0x00, 0x02, 0
};

/* Full-speed USB Serial CDC ACM (IAD + Comm iface + Data iface). */
static const uint8_t k_cdc_dev[] = {
    18, 0x01, 0x00, 0x02, 0xEF, 0x02, 0x01, 64,
    0x34, 0x12, 0x20, 0x00, 0x00, 0x01, 1, 2, 3, 1
};
static const uint8_t k_cdc_cfg[] = {
    9, 0x02, 56, 0, 2, 1, 0, 0x80, 50,
    /* IAD covering interfaces 0..1 */
    8, 0x0B, 0, 2, 0x02, 0x02, 0x01, 0,
    /* Interface 0: CDC Control */
    9, 0x04, 0, 0, 1, 0x02, 0x02, 0x01, 0,
    7, 0x05, 0x83, 0x03, 16, 0, 16,
    /* Interface 1: CDC Data */
    9, 0x04, 1, 0, 2, 0x0A, 0x00, 0x00, 0,
    7, 0x05, 0x81, 0x02, 64, 0, 0,
    7, 0x05, 0x02, 0x02, 64, 0, 0
};

/* Full-speed Composite: HID keyboard (if0) + Mass storage (if1). */
static const uint8_t k_comp_dev[] = {
    18, 0x01, 0x00, 0x02, 0x00, 0x00, 0x00, 64,
    0x34, 0x12, 0x30, 0x00, 0x00, 0x01, 1, 2, 3, 1
};
static const uint8_t k_comp_cfg[] = {
    9, 0x02, 57, 0, 2, 1, 0, 0x80, 100,
    /* Interface 0: HID */
    9, 0x04, 0, 0, 1, 0x03, 0x01, 0x01, 0,
    9, 0x21, 0x11, 0x01, 0x00, 0x01, 0x22, 63, 0,
    7, 0x05, 0x81, 0x03, 8, 0, 10,
    /* Interface 1: Mass Storage */
    9, 0x04, 1, 0, 2, 0x08, 0x06, 0x50, 0,
    7, 0x05, 0x82, 0x02, 64, 0, 0,
    7, 0x05, 0x03, 0x02, 64, 0, 0
};

/* Full-speed device offering 2 configurations (val=1 HID, val=2 vendor). */
static const uint8_t k_multicfg_dev[] = {
    18, 0x01, 0x00, 0x02, 0x00, 0x00, 0x00, 64,
    0x34, 0x12, 0x40, 0x00, 0x00, 0x01, 1, 2, 0, 2
};
static const uint8_t k_multicfg_cfg1[] = {
    9, 0x02, 25, 0, 1, 1, 0, 0x80, 50,
    9, 0x04, 0, 0, 1, 0x03, 0x01, 0x01, 0,
    7, 0x05, 0x81, 0x03, 8, 0, 10
};
static const uint8_t k_multicfg_cfg2[] = {
    9, 0x02, 32, 0, 1, 2, 0, 0xC0, 0,
    9, 0x04, 0, 0, 2, 0xFF, 0x00, 0x00, 0,
    7, 0x05, 0x81, 0x02, 64, 0, 0,
    7, 0x05, 0x02, 0x02, 64, 0, 0
};

/* Bad short device descriptor (invalid bLength = 10). */
static const uint8_t k_bad_short_dev[] = {
    10, 0x01, 0x00, 0x02, 0x00, 0x00, 0x00, 8,
    0x34, 0x12, 0x99, 0x00, 0x00, 0x01, 0, 0, 0, 1
};

/* Device descriptor with invalid bMaxPacketSize0 (12). */
static const uint8_t k_bad_mps_dev[] = {
    18, 0x01, 0x00, 0x02, 0x00, 0x00, 0x00, 12,
    0x34, 0x12, 0x98, 0x00, 0x00, 0x01, 0, 0, 0, 1
};

/* USB 3.0 device descriptor (unsupported by USB 1.x/2.x parser baseline). */
static const uint8_t k_usb3_dev[] = {
    18, 0x01, 0x00, 0x03, 0x00, 0x00, 0x00, 64,
    0x34, 0x12, 0x97, 0x00, 0x00, 0x01, 0, 0, 0, 1
};

/* Low-speed device with illegal Bulk endpoint. */
static const uint8_t k_ls_bulk_cfg[] = {
    9, 0x02, 25, 0, 1, 1, 0, 0x80, 50,
    9, 0x04, 0, 0, 1, 0xFF, 0x00, 0x00, 0,
    7, 0x05, 0x81, 0x02, 8, 0, 0
};

/* High-speed device with illegal 64-byte Bulk endpoint (must be 512). */
static const uint8_t k_hs_bad_bulk_cfg[] = {
    9, 0x02, 25, 0, 1, 1, 0, 0x80, 50,
    9, 0x04, 0, 0, 1, 0x08, 0x06, 0x50, 0,
    7, 0x05, 0x81, 0x02, 64, 0, 0
};

/* Config with zero-length inner descriptor. */
static const uint8_t k_cfg_zero_len[] = {
    9, 0x02, 20, 0, 1, 1, 0, 0x80, 50,
    9, 0x04, 0, 0, 0, 0xFF, 0x00, 0x00, 0,
    0, 0x00
};

/* Config header claiming wTotalLength > BH_USB_ENUM_CONFIG_BUF_SIZE (1024). */
static const uint8_t k_cfg_oversized[] = {
    9, 0x02, 0x00, 0x08, 1, 1, 0, 0x80, 50 /* wTotalLength = 2048 */
};

void usb_fixture_init_keyboard(bh_usb_vdev_t *vdev)
{
    bh_usb_vdev_init(vdev, BH_USB_SPEED_LOW, k_kbd_dev, sizeof(k_kbd_dev));
    (void)bh_usb_vdev_add_config(vdev, k_kbd_cfg, sizeof(k_kbd_cfg), 1u);
}

void usb_fixture_init_mouse(bh_usb_vdev_t *vdev)
{
    bh_usb_vdev_init(vdev, BH_USB_SPEED_FULL, k_mouse_dev, sizeof(k_mouse_dev));
    (void)bh_usb_vdev_add_config(vdev, k_mouse_cfg, sizeof(k_mouse_cfg), 1u);
}

void usb_fixture_init_mass_storage(bh_usb_vdev_t *vdev)
{
    bh_usb_vdev_init(vdev, BH_USB_SPEED_HIGH, k_msc_dev, sizeof(k_msc_dev));
    (void)bh_usb_vdev_add_config(vdev, k_msc_cfg, sizeof(k_msc_cfg), 1u);
}

void usb_fixture_init_serial_cdc(bh_usb_vdev_t *vdev)
{
    bh_usb_vdev_init(vdev, BH_USB_SPEED_FULL, k_cdc_dev, sizeof(k_cdc_dev));
    (void)bh_usb_vdev_add_config(vdev, k_cdc_cfg, sizeof(k_cdc_cfg), 1u);
}

void usb_fixture_init_composite(bh_usb_vdev_t *vdev)
{
    bh_usb_vdev_init(vdev, BH_USB_SPEED_FULL, k_comp_dev, sizeof(k_comp_dev));
    (void)bh_usb_vdev_add_config(vdev, k_comp_cfg, sizeof(k_comp_cfg), 1u);
}

void usb_fixture_init_multi_config(bh_usb_vdev_t *vdev)
{
    bh_usb_vdev_init(vdev, BH_USB_SPEED_FULL, k_multicfg_dev, sizeof(k_multicfg_dev));
    (void)bh_usb_vdev_add_config(vdev, k_multicfg_cfg1, sizeof(k_multicfg_cfg1), 1u);
    (void)bh_usb_vdev_add_config(vdev, k_multicfg_cfg2, sizeof(k_multicfg_cfg2), 2u);
}

void usb_fixture_init_bad_short_desc(bh_usb_vdev_t *vdev)
{
    bh_usb_vdev_init(vdev, BH_USB_SPEED_LOW, k_bad_short_dev, sizeof(k_bad_short_dev));
    (void)bh_usb_vdev_add_config(vdev, k_kbd_cfg, sizeof(k_kbd_cfg), 1u);
}

void usb_fixture_init_bad_full_desc_mps(bh_usb_vdev_t *vdev)
{
    bh_usb_vdev_init(vdev, BH_USB_SPEED_FULL, k_bad_mps_dev, sizeof(k_bad_mps_dev));
    (void)bh_usb_vdev_add_config(vdev, k_mouse_cfg, sizeof(k_mouse_cfg), 1u);
}

void usb_fixture_init_bad_usb3_version(bh_usb_vdev_t *vdev)
{
    bh_usb_vdev_init(vdev, BH_USB_SPEED_HIGH, k_usb3_dev, sizeof(k_usb3_dev));
    (void)bh_usb_vdev_add_config(vdev, k_msc_cfg, sizeof(k_msc_cfg), 1u);
}

void usb_fixture_init_ls_with_bulk_ep(bh_usb_vdev_t *vdev)
{
    bh_usb_vdev_init(vdev, BH_USB_SPEED_LOW, k_kbd_dev, sizeof(k_kbd_dev));
    (void)bh_usb_vdev_add_config(vdev, k_ls_bulk_cfg, sizeof(k_ls_bulk_cfg), 1u);
}

void usb_fixture_init_hs_with_fs_bulk_ep(bh_usb_vdev_t *vdev)
{
    bh_usb_vdev_init(vdev, BH_USB_SPEED_HIGH, k_msc_dev, sizeof(k_msc_dev));
    (void)bh_usb_vdev_add_config(vdev, k_hs_bad_bulk_cfg, sizeof(k_hs_bad_bulk_cfg), 1u);
}

void usb_fixture_init_bad_config_zero_len(bh_usb_vdev_t *vdev)
{
    bh_usb_vdev_init(vdev, BH_USB_SPEED_FULL, k_mouse_dev, sizeof(k_mouse_dev));
    (void)bh_usb_vdev_add_config(vdev, k_cfg_zero_len, sizeof(k_cfg_zero_len), 1u);
}

void usb_fixture_init_oversized_config(bh_usb_vdev_t *vdev)
{
    bh_usb_vdev_init(vdev, BH_USB_SPEED_FULL, k_mouse_dev, sizeof(k_mouse_dev));
    (void)bh_usb_vdev_add_config(vdev, k_cfg_oversized, sizeof(k_cfg_oversized), 1u);
}

void usb_fixture_init_truncated_config(bh_usb_vdev_t *vdev)
{
    bh_usb_vdev_init(vdev, BH_USB_SPEED_FULL, k_mouse_dev, sizeof(k_mouse_dev));
    (void)bh_usb_vdev_add_config(vdev, k_mouse_cfg, sizeof(k_mouse_cfg), 1u);
    vdev->override_config_reply_len = true;
    vdev->config_reply_len = 16u; /* Shorter than wTotalLength (34) */
}
