// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_ADDRESS_POOL_H
#define BHARAT_DRIVER_USB_ADDRESS_POOL_H

/*
 * Bounded USB bus address allocator (USB 2.0 section 9.4.6).
 *
 * Addresses 1..127 may be assigned to devices on a single bus.
 * Address 0 is reserved as the default enumeration address and is serialized
 * across all ports on the bus so two devices are never addressed as 0 at once.
 *
 * Address lifecycle:
 *
 *   free --alloc--> assigned --mark_retiring--> retiring --release--> free
 *                       |                        |
 *                       +----mark_quarantined----+--> quarantined
 *                                                       |
 *                                     reclaim_quarantined (only after
 *                                     confirmed controller quiescence) --> free
 *
 * - `allocated` (assigned): device is expected to answer at this address.
 * - `retiring`: an in-flight transfer/cancel may still reference the address.
 * - `quarantined`: controller state is unknown. The address MUST NOT be
 *   allocated again until bh_usb_address_pool_reclaim_quarantined() succeeds
 *   after verified quiescence.
 *
 * `active_count` counts every owned address (assigned + retiring +
 * quarantined) and is bounded by `max_addresses`. Zero heap allocation, zero
 * global mutable state.
 */

#include "usb_transport.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BH_USB_DEFAULT_ADDRESS  0u
#define BH_USB_MIN_DEVICE_ADDR  1u
#define BH_USB_MAX_DEVICE_ADDR  127u

typedef struct {
    /* Bit i set => address i is allocated (bits 1..127 used). */
    uint64_t allocated[2];
    /* Bit i set => address i is retiring and must not be reused yet. */
    uint64_t retiring[2];
    /* Bit i set => address i is quarantined (controller state unknown). */
    uint64_t quarantined[2];
    uint8_t max_addresses;
    uint8_t active_count;
    bool default_addr_busy;
    uint32_t default_addr_owner_port;
    uint8_t next_hint;
} bh_usb_address_pool_t;

bh_usb_status_t bh_usb_address_pool_init(bh_usb_address_pool_t *pool,
                                         uint8_t max_addresses);

bh_usb_status_t bh_usb_address_pool_acquire_default(bh_usb_address_pool_t *pool,
                                                    uint32_t port);

bh_usb_status_t bh_usb_address_pool_release_default(bh_usb_address_pool_t *pool,
                                                    uint32_t port);

bool bh_usb_address_pool_default_busy(const bh_usb_address_pool_t *pool);

bh_usb_status_t bh_usb_address_pool_alloc(bh_usb_address_pool_t *pool,
                                          uint8_t *out_addr);

bh_usb_status_t bh_usb_address_pool_mark_retiring(bh_usb_address_pool_t *pool,
                                                  uint8_t addr);

/* Return a retiring address to the assigned state after proven completion. */
bh_usb_status_t bh_usb_address_pool_unretire(bh_usb_address_pool_t *pool,
                                             uint8_t addr);

/* Move an owned (assigned or retiring) address into quarantine. */
bh_usb_status_t bh_usb_address_pool_mark_quarantined(bh_usb_address_pool_t *pool,
                                                     uint8_t addr);

/* Release an assigned or retiring address (never a quarantined one). */
bh_usb_status_t bh_usb_address_pool_release(bh_usb_address_pool_t *pool,
                                            uint8_t addr);

/* Release a quarantined address only after confirmed quiescence. */
bh_usb_status_t bh_usb_address_pool_reclaim_quarantined(bh_usb_address_pool_t *pool,
                                                        uint8_t addr);

bool bh_usb_address_pool_is_allocated(const bh_usb_address_pool_t *pool,
                                      uint8_t addr);

bool bh_usb_address_pool_is_retiring(const bh_usb_address_pool_t *pool,
                                     uint8_t addr);

bool bh_usb_address_pool_is_quarantined(const bh_usb_address_pool_t *pool,
                                        uint8_t addr);

uint8_t bh_usb_address_pool_active_count(const bh_usb_address_pool_t *pool);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_ADDRESS_POOL_H */
