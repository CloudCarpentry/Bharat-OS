// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "usb_hub.h"
#include "usb_control.h"

int main(void)
{
    bh_usb_setup_packet_t setup;

    assert(bh_usb_hub_make_get_port_status_setup(2u, &setup) == BH_USB_OK);
    assert(setup.bmRequestType == 0xA3u && setup.wIndex == 2u && setup.wLength == 4u);

    assert(bh_usb_hub_make_port_power_on_setup(3u, &setup) == BH_USB_OK);
    assert(setup.bRequest == BH_USB_REQ_SET_FEATURE && setup.wValue == BH_USB_HUB_PORT_FEATURE_POWER && setup.wIndex == 3u);

    assert(bh_usb_hub_make_port_power_off_setup(3u, &setup) == BH_USB_OK);
    assert(setup.bRequest == BH_USB_REQ_CLEAR_FEATURE && setup.wValue == BH_USB_HUB_PORT_FEATURE_POWER);

    assert(bh_usb_hub_make_port_reset_setup(4u, &setup) == BH_USB_OK);
    assert(setup.bRequest == BH_USB_REQ_SET_FEATURE && setup.wValue == BH_USB_HUB_PORT_FEATURE_RESET);

    /* invalid port 0 */
    assert(bh_usb_hub_make_get_port_status_setup(0u, &setup) != BH_USB_OK);

    /* unsupported protocol reporting */
    bh_usb_device_desc_t dev;
    memset(&dev, 0, sizeof(dev));
    dev.bDeviceClass = BH_USB_CLASS_HUB;
    dev.bDeviceSubClass = 0u;
    dev.bDeviceProtocol = 1u; /* single TT */
    dev.bcdUSB = 0x0200u;
    bh_usb_hub_tt_mode_t mode;
    /* full speed hub with TT protocol should be unsupported */
    assert(bh_usb_hub_validate_hub_device(&dev, BH_USB_SPEED_FULL, &mode) == BH_USB_ERR_UNSUPPORTED);
    /* high speed ok */
    assert(bh_usb_hub_validate_hub_device(&dev, BH_USB_SPEED_HIGH, &mode) == BH_USB_OK);
    assert(mode == BH_USB_HUB_TT_SINGLE);

    /* USB 3.x rejected */
    dev.bcdUSB = 0x0300u;
    dev.bDeviceProtocol = 0u;
    assert(bh_usb_hub_validate_hub_device(&dev, BH_USB_SPEED_HIGH, &mode) == BH_USB_ERR_UNSUPPORTED);

    printf("PASS: test_hub_requests\n");
    return 0;
}
