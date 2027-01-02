// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_TRANSPORT_H
#define BHARAT_DRIVER_USB_TRANSPORT_H

/*
 * Controller-independent USB host transport contract (USB 2.0 Chapter 9).
 *
 * This interface separates the enumeration state machine from any concrete
 * host controller (xHCI, EHCI, embedded USB, or the host-only virtual HCD).
 * No MMIO, interrupts, DMA, PCI, heap allocation, or scheduler primitives
 * appear in this contract.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BH_USB_OK = 0,
    /* Asynchronous operation accepted; completion will arrive later. */
    BH_USB_IN_PROGRESS = 1,

    BH_USB_ERR_INVALID_ARG = -1,
    BH_USB_ERR_NO_DEVICE = -2,
    BH_USB_ERR_NO_SPACE = -3,
    BH_USB_ERR_LIMIT = -4,
    BH_USB_ERR_BUSY = -5,
    BH_USB_ERR_TIMEOUT = -6,
    BH_USB_ERR_CANCELLED = -7,
    BH_USB_ERR_STALL = -8,
    BH_USB_ERR_IO = -9,
    BH_USB_ERR_PROTOCOL = -10,
    BH_USB_ERR_DISCONNECTED = -11,
    BH_USB_ERR_STALE = -12,
    BH_USB_ERR_BAD_STATE = -13,
    BH_USB_ERR_DESCRIPTOR = -14,
    BH_USB_ERR_UNSUPPORTED = -15,
    BH_USB_ERR_NO_ADDRESS = -16
} bh_usb_status_t;

typedef enum {
    BH_USB_SPEED_UNKNOWN = 0,
    BH_USB_SPEED_LOW = 1,  /* 1.5 Mbps (USB 1.0/1.1/2.0) */
    BH_USB_SPEED_FULL = 2, /* 12 Mbps  (USB 1.0/1.1/2.0) */
    BH_USB_SPEED_HIGH = 3  /* 480 Mbps (USB 2.0) */
} bh_usb_speed_t;

typedef enum {
    BH_USB_DIR_OUT = 0,
    BH_USB_DIR_IN = 1
} bh_usb_dir_t;

typedef struct {
    bool connected;
    bool enabled;
    bool reset_active;
    bool overcurrent;
    bool connect_changed;
    bh_usb_speed_t speed;
} bh_usb_port_status_t;

/* Host-endian USB 2.0 section 9.3 setup packet. */
typedef struct {
    uint8_t bmRequestType;
    uint8_t bRequest;
    uint16_t wValue;
    uint16_t wIndex;
    uint16_t wLength;
} bh_usb_setup_packet_t;

/*
 * One control transfer submitted to a host controller backend.
 * `data` is caller-owned storage valid until completion or confirmed cancel.
 */
typedef struct {
    uint32_t port;
    uint8_t device_address;
    uint8_t ep0_max_packet_size;
    bh_usb_speed_t speed;
    bh_usb_dir_t direction;
    bh_usb_setup_packet_t setup;
    uint8_t setup_wire[8];
    uint8_t *data;
    uint16_t length;
    uint64_t timeout_ns;
} bh_usb_control_request_t;

typedef struct {
    uint64_t transaction_id;
    uint32_t port;
    uint8_t device_address;
    uint64_t generation;
    bh_usb_status_t status;
    uint16_t bytes_transferred;
} bh_usb_completion_t;

typedef struct {
    /*
     * Assert (assert_reset == true) or deassert (assert_reset == false)
     * reset signaling on `port`.
     */
    bh_usb_status_t (*reset_port)(void *context, uint32_t port, bool assert_reset);

    /* Query current link/power/speed state of `port`. */
    bh_usb_status_t (*port_status)(void *context, uint32_t port,
                                   bh_usb_port_status_t *out_status);

    /*
     * Submit a control transfer tagged with a unique non-zero `transaction_id`.
     * May return BH_USB_IN_PROGRESS for asynchronous completion via
     * bh_usb_enum_on_completion().
     */
    bh_usb_status_t (*submit_control)(void *context,
                                      const bh_usb_control_request_t *request,
                                      uint64_t transaction_id);

    /*
     * Cancel an in-flight control transfer.
     *   BH_USB_OK          cancellation complete immediately; no later completion
     *                      will be delivered (or if one arrives, it is ignored).
     *   BH_USB_IN_PROGRESS cancellation requested; caller must keep buffers and
     *                      device address reserved until completion arrives.
     *   BH_USB_ERR_NOT_FOUND / BH_USB_ERR_NO_DEVICE treated safely by caller.
     */
    bh_usb_status_t (*cancel_transfer)(void *context, uint64_t transaction_id);
} bh_usb_transport_ops_t;

/* Monotonic nanosecond clock injected by the caller (no wall-clock sleeps). */
typedef struct {
    uint64_t (*now_ns)(void *context);
} bh_usb_clock_ops_t;

const char *bh_usb_status_string(bh_usb_status_t status);
const char *bh_usb_speed_string(bh_usb_speed_t speed);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_TRANSPORT_H */
