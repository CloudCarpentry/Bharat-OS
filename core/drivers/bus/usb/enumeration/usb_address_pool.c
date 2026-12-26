// SPDX-License-Identifier: MIT
#include "usb_address_pool.h"

static bool bitmap_get(const uint64_t bits[2], uint8_t addr)
{
    uint8_t word = (uint8_t)(addr >> 6);
    uint8_t bit = (uint8_t)(addr & 63u);
    return ((bits[word] >> bit) & UINT64_C(1)) != 0u;
}

static void bitmap_set(uint64_t bits[2], uint8_t addr)
{
    uint8_t word = (uint8_t)(addr >> 6);
    uint8_t bit = (uint8_t)(addr & 63u);
    bits[word] |= (UINT64_C(1) << bit);
}

static void bitmap_clear(uint64_t bits[2], uint8_t addr)
{
    uint8_t word = (uint8_t)(addr >> 6);
    uint8_t bit = (uint8_t)(addr & 63u);
    bits[word] &= ~(UINT64_C(1) << bit);
}

static bool addr_valid(uint8_t addr)
{
    return addr >= BH_USB_MIN_DEVICE_ADDR && addr <= BH_USB_MAX_DEVICE_ADDR;
}

bh_usb_status_t bh_usb_address_pool_init(bh_usb_address_pool_t *pool,
                                         uint8_t max_addresses)
{
    if (!pool || max_addresses == 0u || max_addresses > BH_USB_MAX_DEVICE_ADDR) {
        return BH_USB_ERR_INVALID_ARG;
    }
    pool->allocated[0] = 0u;
    pool->allocated[1] = 0u;
    pool->retiring[0] = 0u;
    pool->retiring[1] = 0u;
    pool->quarantined[0] = 0u;
    pool->quarantined[1] = 0u;
    pool->max_addresses = max_addresses;
    pool->active_count = 0u;
    pool->default_addr_busy = false;
    pool->default_addr_owner_port = 0u;
    pool->next_hint = BH_USB_MIN_DEVICE_ADDR;
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_address_pool_acquire_default(bh_usb_address_pool_t *pool,
                                                    uint32_t port)
{
    if (!pool) {
        return BH_USB_ERR_INVALID_ARG;
    }
    if (pool->default_addr_busy) {
        if (pool->default_addr_owner_port == port) {
            return BH_USB_OK;
        }
        return BH_USB_ERR_BUSY;
    }
    pool->default_addr_busy = true;
    pool->default_addr_owner_port = port;
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_address_pool_release_default(bh_usb_address_pool_t *pool,
                                                    uint32_t port)
{
    if (!pool) {
        return BH_USB_ERR_INVALID_ARG;
    }
    if (!pool->default_addr_busy) {
        return BH_USB_OK;
    }
    if (pool->default_addr_owner_port != port) {
        return BH_USB_ERR_BAD_STATE;
    }
    pool->default_addr_busy = false;
    pool->default_addr_owner_port = 0u;
    return BH_USB_OK;
}

bool bh_usb_address_pool_default_busy(const bh_usb_address_pool_t *pool)
{
    if (!pool) {
        return false;
    }
    return pool->default_addr_busy;
}

bh_usb_status_t bh_usb_address_pool_alloc(bh_usb_address_pool_t *pool,
                                          uint8_t *out_addr)
{
    if (!pool || !out_addr) {
        return BH_USB_ERR_INVALID_ARG;
    }
    if (pool->active_count >= pool->max_addresses) {
        return BH_USB_ERR_NO_ADDRESS;
    }

    uint8_t start = pool->next_hint;
    if (!addr_valid(start)) {
        start = BH_USB_MIN_DEVICE_ADDR;
    }

    for (uint8_t i = 0u; i < BH_USB_MAX_DEVICE_ADDR; i++) {
        uint8_t cand = (uint8_t)(BH_USB_MIN_DEVICE_ADDR +
                                 ((uint32_t)(start - BH_USB_MIN_DEVICE_ADDR + i) %
                                  BH_USB_MAX_DEVICE_ADDR));
        if (!bitmap_get(pool->allocated, cand) &&
            !bitmap_get(pool->retiring, cand) &&
            !bitmap_get(pool->quarantined, cand)) {
            bitmap_set(pool->allocated, cand);
            pool->active_count++;
            pool->next_hint = (cand == BH_USB_MAX_DEVICE_ADDR)
                                  ? BH_USB_MIN_DEVICE_ADDR
                                  : (uint8_t)(cand + 1u);
            *out_addr = cand;
            return BH_USB_OK;
        }
    }

    return BH_USB_ERR_NO_ADDRESS;
}

bh_usb_status_t bh_usb_address_pool_mark_retiring(bh_usb_address_pool_t *pool,
                                                  uint8_t addr)
{
    if (!pool || !addr_valid(addr)) {
        return BH_USB_ERR_INVALID_ARG;
    }
    if (!bitmap_get(pool->allocated, addr)) {
        return BH_USB_ERR_BAD_STATE;
    }
    bitmap_clear(pool->allocated, addr);
    bitmap_set(pool->retiring, addr);
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_address_pool_unretire(bh_usb_address_pool_t *pool,
                                             uint8_t addr)
{
    if (!pool || !addr_valid(addr)) {
        return BH_USB_ERR_INVALID_ARG;
    }
    if (!bitmap_get(pool->retiring, addr)) {
        return BH_USB_ERR_BAD_STATE;
    }
    bitmap_clear(pool->retiring, addr);
    bitmap_set(pool->allocated, addr);
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_address_pool_mark_quarantined(bh_usb_address_pool_t *pool,
                                                     uint8_t addr)
{
    if (!pool || !addr_valid(addr)) {
        return BH_USB_ERR_INVALID_ARG;
    }
    bool is_alloc = bitmap_get(pool->allocated, addr);
    bool is_ret = bitmap_get(pool->retiring, addr);
    if (!is_alloc && !is_ret) {
        return BH_USB_ERR_BAD_STATE;
    }
    bitmap_clear(pool->allocated, addr);
    bitmap_clear(pool->retiring, addr);
    bitmap_set(pool->quarantined, addr);
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_address_pool_release(bh_usb_address_pool_t *pool,
                                            uint8_t addr)
{
    if (!pool || !addr_valid(addr)) {
        return BH_USB_ERR_INVALID_ARG;
    }
    if (bitmap_get(pool->quarantined, addr)) {
        /* Quarantined addresses need confirmed quiescence via reclaim. */
        return BH_USB_ERR_BAD_STATE;
    }
    bool is_alloc = bitmap_get(pool->allocated, addr);
    bool is_ret = bitmap_get(pool->retiring, addr);
    if (!is_alloc && !is_ret) {
        return BH_USB_ERR_BAD_STATE;
    }
    bitmap_clear(pool->allocated, addr);
    bitmap_clear(pool->retiring, addr);
    if (pool->active_count > 0u) {
        pool->active_count--;
    }
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_address_pool_reclaim_quarantined(bh_usb_address_pool_t *pool,
                                                        uint8_t addr)
{
    if (!pool || !addr_valid(addr)) {
        return BH_USB_ERR_INVALID_ARG;
    }
    if (!bitmap_get(pool->quarantined, addr)) {
        return BH_USB_ERR_BAD_STATE;
    }
    bitmap_clear(pool->quarantined, addr);
    if (pool->active_count > 0u) {
        pool->active_count--;
    }
    return BH_USB_OK;
}

bool bh_usb_address_pool_is_allocated(const bh_usb_address_pool_t *pool,
                                      uint8_t addr)
{
    if (!pool || !addr_valid(addr)) {
        return false;
    }
    return bitmap_get(pool->allocated, addr);
}

bool bh_usb_address_pool_is_retiring(const bh_usb_address_pool_t *pool,
                                     uint8_t addr)
{
    if (!pool || !addr_valid(addr)) {
        return false;
    }
    return bitmap_get(pool->retiring, addr);
}

bool bh_usb_address_pool_is_quarantined(const bh_usb_address_pool_t *pool,
                                        uint8_t addr)
{
    if (!pool || !addr_valid(addr)) {
        return false;
    }
    return bitmap_get(pool->quarantined, addr);
}

uint8_t bh_usb_address_pool_active_count(const bh_usb_address_pool_t *pool)
{
    if (!pool) {
        return 0u;
    }
    return pool->active_count;
}
