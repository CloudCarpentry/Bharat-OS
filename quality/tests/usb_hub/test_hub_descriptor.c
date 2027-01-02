// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "usb_hub.h"

static void make_hub_desc(uint8_t *buf, uint8_t ports)
{
    size_t bitmap = (ports + 1u + 7u) / 8u;
    size_t len = 7u + bitmap * 2u;
    memset(buf, 0, len);
    buf[0] = (uint8_t)len;
    buf[1] = BH_USB_HUB_DESCRIPTOR_TYPE;
    buf[2] = ports;
    /* characteristics: individual power, individual overcurrent, no TT */
    buf[3] = 0x11u; /* power mode 01, overcurrent mode 01 (bits 3-4 = 01 -> 0x08? adjust) */
    /* simpler: ganged power + global overcurrent */
    buf[3] = 0x00u;
    buf[4] = 0x00u;
    buf[5] = 50u; /* pwr on 2 pwr good */
    buf[6] = 100u; /* hub current */
    for (size_t i = 0u; i < bitmap; i++) {
        buf[7u + i] = 0x00u;
        buf[7u + bitmap + i] = 0xFFu; /* port power control mask all 1 */
    }
}

int main(void)
{
    uint8_t buf[64];
    bh_usb_hub_descriptor_t desc;

    make_hub_desc(buf, 4u);
    assert(bh_usb_hub_parse_descriptor(buf, buf[0], &desc) == BH_USB_OK);
    assert(desc.bNbrPorts == 4u);
    assert(desc.bPwrOn2PwrGood == 50u);
    assert(desc.bHubContrCurrent == 100u);
    assert(desc.bitmap_bytes == 1u);

    /* truncated */
    assert(bh_usb_hub_parse_descriptor(buf, buf[0] - 1u, &desc) != BH_USB_OK);

    /* invalid port count 0 */
    buf[2] = 0u;
    assert(bh_usb_hub_parse_descriptor(buf, buf[0], &desc) != BH_USB_OK);

    /* invalid type */
    make_hub_desc(buf, 4u);
    buf[1] = 0x20u;
    assert(bh_usb_hub_parse_descriptor(buf, buf[0], &desc) != BH_USB_OK);

    /* invalid bLength */
    make_hub_desc(buf, 4u);
    buf[0] = buf[0] + 1u;
    assert(bh_usb_hub_parse_descriptor(buf, buf[0], &desc) != BH_USB_OK);

    /* 8 ports -> 2 bitmap bytes */
    make_hub_desc(buf, 8u);
    assert(bh_usb_hub_parse_descriptor(buf, buf[0], &desc) == BH_USB_OK);
    assert(desc.bitmap_bytes == 2u);

    /* reserved characteristics bits */
    make_hub_desc(buf, 4u);
    buf[4] = 0x01u; /* reserved bits 8..15 */
    assert(bh_usb_hub_parse_descriptor(buf, buf[0], &desc) != BH_USB_OK);

    printf("PASS: test_hub_descriptor\n");
    return 0;
}
