// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_ENUM_H
#define BHARAT_DRIVER_USB_ENUM_H

/*
 * Controller-independent, event-driven USB 1.x/2.x enumeration engine
 * (BH-USB-002, hardened by BH-USB-002R).
 *
 * Properties:
 *   - Freestanding C11. No dynamic allocation, no global mutable state,
 *     no floating point, no busy-wait loops, no scheduler dependency.
 *   - Reentrant independent enumerator instances (one per bus controller).
 *   - Reuses bh_usb_descriptor parser and adds speed-aware validation.
 *   - Acquires default address 0 ownership BEFORE enabling a device that can
 *     answer at address 0, and holds it until the device moves to its assigned
 *     address or is reliably isolated.
 *   - Explicit monotonic deadlines, bounded retries, cancellation
 *     confirmation, quarantine of unconfirmed resources, and safe address
 *     reuse only after verified quiescence.
 */

#include "usb_address_pool.h"
#include "usb_device.h"
#include "usb_transport.h"

#ifdef __cplusplus
extern "C" {
#endif

/* USB 2.0 Chapter 7 / Chapter 9 default timing values (nanoseconds). */
#define BH_USB_DEFAULT_DEBOUNCE_NS            UINT64_C(100000000) /* 100 ms */
#define BH_USB_DEFAULT_RESET_PULSE_NS         UINT64_C(10000000)  /*  10 ms */
#define BH_USB_DEFAULT_RESET_RECOVERY_NS      UINT64_C(10000000)  /*  10 ms */
#define BH_USB_DEFAULT_SET_ADDR_SETTLE_NS     UINT64_C(2000000)   /*   2 ms */
#define BH_USB_DEFAULT_TRANSFER_TIMEOUT_NS    UINT64_C(500000000) /* 500 ms */
#define BH_USB_DEFAULT_DEFAULT_ADDR_WAIT_NS   UINT64_C(1000000000) /* 1 s */
#define BH_USB_DEFAULT_CLEANUP_TIMEOUT_NS     UINT64_C(200000000) /* 200 ms */
#define BH_USB_DEFAULT_RECOVERY_TIMEOUT_NS    UINT64_C(500000000) /* 500 ms */
#define BH_USB_DEFAULT_MAX_RETRIES            3u
#define BH_USB_DEFAULT_MAX_CANCEL_RETRIES     3u
#define BH_USB_DEFAULT_MAX_RECOVERY_RETRIES   2u

/*
 * Known descriptor-layer boundary:
 *   bh_usb_parse_device_desc() and bh_usb_validate_configuration() do not take
 *   the negotiated link speed. Enumeration adds speed-aware validation on top
 *   without weakening or bypassing the descriptor parser.
 */
bh_usb_status_t bh_usb_validate_device_for_speed(const bh_usb_device_desc_t *dev,
                                                 bh_usb_speed_t speed);

bh_usb_status_t bh_usb_validate_config_for_speed(const uint8_t *buf, size_t len,
                                                 bh_usb_speed_t speed);

typedef struct {
    uint64_t debounce_ns;
    uint64_t reset_pulse_ns;
    uint64_t reset_recovery_ns;
    uint64_t set_address_settle_ns;
    uint64_t transfer_timeout_ns;
    uint64_t default_addr_wait_ns;
    uint64_t cleanup_timeout_ns;
    uint64_t recovery_timeout_ns;
    uint8_t max_retries;
    uint8_t max_cancel_retries;
    uint8_t max_recovery_retries;
    uint8_t max_addresses;
    /* 0 selects the first configuration deterministically. */
    uint8_t preferred_config_value;
} bh_usb_enum_config_t;

typedef struct {
    bh_usb_enum_config_t config;
    const bh_usb_transport_ops_t *transport;
    void *transport_ctx;
    const bh_usb_clock_ops_t *clock;
    void *clock_ctx;

    bh_usb_address_pool_t addr_pool;
    bh_usb_device_t devices[BH_USB_ENUM_MAX_DEVICES];

    uint64_t next_tx_id;
    uint64_t next_generation;

    /* Observable counters for diagnostics and host verification. */
    uint64_t stale_completions_ignored;
    uint64_t completed_enumerations;
    uint64_t failed_enumerations;
    uint64_t quarantined_devices;
    uint64_t port_recoveries;
    uint64_t controller_recoveries;
    uint64_t cancel_retries;
    bool controller_degraded;
} bh_usb_enumerator_t;

bh_usb_enum_config_t bh_usb_enum_default_config(void);

bh_usb_status_t bh_usb_enum_init(bh_usb_enumerator_t *e,
                                 const bh_usb_enum_config_t *config,
                                 const bh_usb_transport_ops_t *transport,
                                 void *transport_ctx,
                                 const bh_usb_clock_ops_t *clock,
                                 void *clock_ctx);

bh_usb_status_t bh_usb_enum_on_port_attach(bh_usb_enumerator_t *e,
                                           uint32_t port,
                                           bh_usb_speed_t speed);

bh_usb_status_t bh_usb_enum_on_port_detach(bh_usb_enumerator_t *e,
                                           uint32_t port);

bh_usb_status_t bh_usb_enum_on_completion(bh_usb_enumerator_t *e,
                                          const bh_usb_completion_t *comp);

/*
 * Advance all active port state machines using the injected monotonic clock.
 * Bounded work per call; never loops waiting for time or hardware.
 */
bh_usb_status_t bh_usb_enum_tick(bh_usb_enumerator_t *e);

/*
 * Attempt to reclaim a quarantined port/device after external confirmation
 * that the controller or port is quiescent. Calls the optional transport
 * recovery hooks. Returns BH_USB_OK only when quiescence is positively
 * confirmed and the quarantined resources were released; otherwise the
 * resources stay quarantined and an error is returned.
 */
bh_usb_status_t bh_usb_enum_reclaim_quarantined(bh_usb_enumerator_t *e,
                                                uint32_t port);

const bh_usb_device_t *bh_usb_enum_get_device(const bh_usb_enumerator_t *e,
                                              uint32_t port);

const char *bh_usb_dev_state_string(bh_usb_dev_state_t state);
const char *bh_usb_fail_reason_string(bh_usb_fail_reason_t reason);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_ENUM_H */
