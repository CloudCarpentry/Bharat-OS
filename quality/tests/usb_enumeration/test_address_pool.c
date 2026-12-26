// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "usb_address_pool.h"

int main(void)
{
    bh_usb_address_pool_t pool;
    assert(bh_usb_address_pool_init(&pool, 0u) == BH_USB_ERR_INVALID_ARG);
    assert(bh_usb_address_pool_init(&pool, 128u) == BH_USB_ERR_INVALID_ARG);
    assert(bh_usb_address_pool_init(&pool, 127u) == BH_USB_OK);

    /* Default address 0 serialization across ports */
    assert(bh_usb_address_pool_acquire_default(&pool, 1u) == BH_USB_OK);
    assert(bh_usb_address_pool_default_busy(&pool));
    assert(bh_usb_address_pool_acquire_default(&pool, 2u) == BH_USB_ERR_BUSY);
    assert(bh_usb_address_pool_acquire_default(&pool, 1u) == BH_USB_OK);
    assert(bh_usb_address_pool_release_default(&pool, 2u) == BH_USB_ERR_BAD_STATE);
    assert(bh_usb_address_pool_release_default(&pool, 1u) == BH_USB_OK);
    assert(!bh_usb_address_pool_default_busy(&pool));
    assert(bh_usb_address_pool_acquire_default(&pool, 2u) == BH_USB_OK);
    assert(bh_usb_address_pool_release_default(&pool, 2u) == BH_USB_OK);

    /* Allocate all 127 addresses: no 0, no duplicates, exhausted returns error */
    bool seen[128];
    memset(seen, 0, sizeof(seen));
    uint8_t addr = 0u;
    for (int i = 0; i < 127; i++) {
        assert(bh_usb_address_pool_alloc(&pool, &addr) == BH_USB_OK);
        assert(addr >= 1u && addr <= 127u);
        assert(!seen[addr]);
        seen[addr] = true;
    }
    assert(bh_usb_address_pool_active_count(&pool) == 127u);
    assert(bh_usb_address_pool_alloc(&pool, &addr) == BH_USB_ERR_NO_ADDRESS);

    /* Retiring address must NOT be reused until released */
    assert(bh_usb_address_pool_mark_retiring(&pool, 10u) == BH_USB_OK);
    assert(!bh_usb_address_pool_is_allocated(&pool, 10u));
    assert(bh_usb_address_pool_is_retiring(&pool, 10u));
    assert(bh_usb_address_pool_alloc(&pool, &addr) == BH_USB_ERR_NO_ADDRESS);
    assert(bh_usb_address_pool_release(&pool, 10u) == BH_USB_OK);
    assert(bh_usb_address_pool_active_count(&pool) == 126u);
    assert(bh_usb_address_pool_alloc(&pool, &addr) == BH_USB_OK);
    assert(addr == 10u);

    /* Invalid release and boundary checks */
    assert(bh_usb_address_pool_release(&pool, 0u) == BH_USB_ERR_INVALID_ARG);
    assert(bh_usb_address_pool_release(&pool, 128u) == BH_USB_ERR_INVALID_ARG);
    assert(bh_usb_address_pool_release(&pool, 5u) == BH_USB_OK);
    assert(bh_usb_address_pool_release(&pool, 5u) == BH_USB_ERR_BAD_STATE);

    printf("PASS: test_address_pool\n");
    return 0;
}
