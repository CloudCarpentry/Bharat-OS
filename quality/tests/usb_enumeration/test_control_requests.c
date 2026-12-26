// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include "usb_control.h"
#include "usb_descriptor.h"

int main(void)
{
    bh_usb_setup_packet_t pkt;
    bh_usb_setup_packet_t decoded;
    uint8_t wire[8];

    /* GET_DESCRIPTOR round-trip */
    assert(bh_usb_make_get_descriptor_setup(BH_USB_DESC_TYPE_DEVICE, 0u, 0u, 8u, &pkt) == BH_USB_OK);
    assert(bh_usb_setup_encode(&pkt, wire) == BH_USB_OK);
    assert(wire[0] == 0x80u && wire[1] == 0x06u);
    assert(wire[2] == 0x00u && wire[3] == 0x01u);
    assert(wire[4] == 0x00u && wire[5] == 0x00u);
    assert(wire[6] == 0x08u && wire[7] == 0x00u);
    assert(bh_usb_setup_decode(wire, &decoded) == BH_USB_OK);
    assert(decoded.bmRequestType == pkt.bmRequestType);
    assert(decoded.bRequest == pkt.bRequest);
    assert(decoded.wValue == pkt.wValue);
    assert(decoded.wIndex == pkt.wIndex);
    assert(decoded.wLength == pkt.wLength);

    /* SET_ADDRESS rejects 0 and >127 */
    assert(bh_usb_make_set_address_setup(0u, &pkt) == BH_USB_ERR_INVALID_ARG);
    assert(bh_usb_make_set_address_setup(128u, &pkt) == BH_USB_ERR_INVALID_ARG);
    assert(bh_usb_make_set_address_setup(42u, &pkt) == BH_USB_OK);
    assert(pkt.bmRequestType == 0x00u && pkt.bRequest == 0x05u && pkt.wValue == 42u);

    /* SET_CONFIGURATION / GET_CONFIGURATION / SET_INTERFACE */
    assert(bh_usb_make_set_config_setup(2u, &pkt) == BH_USB_OK);
    assert(pkt.bRequest == 0x09u && pkt.wValue == 2u && pkt.wLength == 0u);
    assert(bh_usb_make_get_config_setup(&pkt) == BH_USB_OK);
    assert(pkt.bRequest == 0x08u && pkt.wLength == 1u);
    assert(bh_usb_make_set_interface_setup(1u, 2u, &pkt) == BH_USB_OK);
    assert(pkt.bmRequestType == 0x01u && pkt.bRequest == 0x0Bu &&
           pkt.wValue == 2u && pkt.wIndex == 1u);

    /* bh_usb_control_prepare validation */
    uint8_t buf[8] = {0};
    bh_usb_control_request_t req;
    assert(bh_usb_make_get_descriptor_setup(BH_USB_DESC_TYPE_DEVICE, 0u, 0u, 8u, &pkt) == BH_USB_OK);
    assert(bh_usb_control_prepare(0u, 0u, 8u, BH_USB_SPEED_LOW, &pkt, buf, 8u, 1000u, &req) == BH_USB_OK);
    assert(req.direction == BH_USB_DIR_IN);
    assert(bh_usb_control_prepare(0u, 0u, 7u, BH_USB_SPEED_LOW, &pkt, buf, 8u, 1000u, &req) == BH_USB_ERR_INVALID_ARG);
    assert(bh_usb_control_prepare(0u, 128u, 8u, BH_USB_SPEED_LOW, &pkt, buf, 8u, 1000u, &req) == BH_USB_ERR_INVALID_ARG);
    assert(bh_usb_control_prepare(0u, 0u, 8u, BH_USB_SPEED_LOW, &pkt, NULL, 8u, 1000u, &req) == BH_USB_ERR_INVALID_ARG);
    assert(bh_usb_control_prepare(0u, 0u, 8u, BH_USB_SPEED_LOW, &pkt, buf, 4u, 1000u, &req) == BH_USB_ERR_INVALID_ARG);
    assert(bh_usb_control_prepare(0u, 0u, 8u, BH_USB_SPEED_LOW, &pkt, buf, 8u, 0u, &req) == BH_USB_ERR_INVALID_ARG);

    /* Status/speed strings non-null */
    assert(bh_usb_status_string(BH_USB_OK) != NULL);
    assert(bh_usb_speed_string(BH_USB_SPEED_HIGH) != NULL);

    printf("PASS: test_control_requests\n");
    return 0;
}
