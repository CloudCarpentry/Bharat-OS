// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "usb_hub.h"

int main(void)
{
    uint8_t buf[32];
    bh_usb_hub_descriptor_t desc;

    /* too short */
    memset(buf, 0, sizeof(buf));
    buf[0] = 4u;
    buf[1] = BH_USB_HUB_DESCRIPTOR_TYPE;
    assert(bh_usb_hub_parse_descriptor(buf, 4u, &desc) != BH_USB_OK);

    /* null */
    assert(bh_usb_hub_parse_descriptor(NULL, 4u, &desc) != BH_USB_OK);
    assert(bh_usb_hub_parse_descriptor(buf, 4u, NULL) != BH_USB_OK);

    /* port count 255 with enough buffer? bitmap_bytes=32, expected 7+64=71 > buf? use large */
    /* invalid port number in request */
    bh_usb_setup_packet_t setup;
    assert(bh_usb_hub_make_get_port_status_setup(0u, &setup) != BH_USB_OK);

    /* invalid port in get_changed_ports capacity */
    uint8_t bmp[1] = { 0xFFu };
    uint8_t ports[1];
    size_t cnt = 0u;
    assert(bh_usb_hub_get_changed_ports(bmp, 1u, 8u, ports, 1u, &cnt) == BH_USB_ERR_LIMIT);

    /* truncated bitmap decode port status */
    uint8_t pbuf[2] = { 0u, 0u };
    bh_usb_hub_port_status_t ps;
    assert(bh_usb_hub_decode_port_status(pbuf, 2u, &ps) != BH_USB_OK);

    printf("PASS: test_malformed_hub\n");
    return 0;
}
