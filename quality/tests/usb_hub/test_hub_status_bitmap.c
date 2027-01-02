// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "usb_hub.h"

int main(void)
{
    uint8_t buf[4];
    bh_usb_hub_port_status_t ps;
    /* connected, enabled, powered, reset changed */
    buf[0] = 0x03u; buf[1] = 0x01u; /* status: connected+enabled, powered */
    buf[2] = 0x10u; buf[3] = 0x00u; /* change: reset changed */
    assert(bh_usb_hub_decode_port_status(buf, 4u, &ps) == BH_USB_OK);
    assert(ps.connected && ps.enabled && ps.powered);
    assert(ps.reset_changed);

    /* truncated */
    assert(bh_usb_hub_decode_port_status(buf, 3u, &ps) != BH_USB_OK);

    /* change bitmap truncated */
    uint8_t bitmap[1] = { 0x06u }; /* ports 2 and 3 changed */
    bool changed[16];
    assert(bh_usb_hub_parse_change_bitmap(bitmap, 1u, 3u, changed, 16u) == BH_USB_OK);
    assert(!changed[0] && changed[1] && changed[2]);
    /* truncated: need 1 byte for 8 ports? for 9 ports need 2 bytes */
    assert(bh_usb_hub_parse_change_bitmap(bitmap, 1u, 9u, changed, 9u) != BH_USB_OK);

    uint8_t ports[10];
    size_t count = 0u;
    uint8_t bmp2[2] = { 0xFFu, 0x03u }; /* ports 1..10 changed */
    assert(bh_usb_hub_get_changed_ports(bmp2, 2u, 10u, ports, 8u, &count) == BH_USB_ERR_LIMIT);
    size_t count2 = 0u;
    assert(bh_usb_hub_get_changed_ports(bmp2, 2u, 10u, ports, 10u, &count2) == BH_USB_OK);
    assert(count2 == 10u);

    /* hub status */
    bh_usb_hub_status_t hs;
    uint8_t hbuf[4] = { 0x00u, 0x00u, 0x02u, 0x00u };
    assert(bh_usb_hub_decode_hub_status(hbuf, 4u, &hs) == BH_USB_OK);
    assert(hs.over_current_changed);

    printf("PASS: test_hub_status_bitmap\n");
    return 0;
}
