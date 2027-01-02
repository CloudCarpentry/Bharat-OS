// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_XHCI_H
#define BHARAT_DRIVER_USB_XHCI_H

/*
 * Portable xHCI host-controller core contracts (BH-USB-P0-005A).
 *
 * This is the hardware-independent foundation of a native xHCI USB host
 * controller driver: TRB encoding, command/transfer rings, event ring
 * consumption, transaction lifecycle, transfer preparation and a deterministic
 * host-only controller model.
 *
 * Scope boundaries:
 *   - Freestanding C11, no heap allocation, no global mutable state.
 *   - No PCI probing, no MMIO register programming, no interrupt registration
 *     and no native DMA mapping. All ring/buffer addresses are caller-supplied
 *     controller-visible (DMA) addresses validated independently of CPU
 *     pointers.
 *   - No dependency on compiler-specific bitfield layouts: every wire field is
 *     accessed through explicit little-endian byte helpers.
 *   - Compile-time limits are bounded and overridable.
 *
 * Normative references:
 *   - eXtensible Host Controller Interface for USB (xHCI) 1.2, sections 4.9,
 *     6.4 (TRBs), 6.4.5 (completion codes) and 6.5 (Event Ring Segment Table).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------------- */
/* Status / error model                                                       */
/* ------------------------------------------------------------------------- */

typedef enum {
    BH_XHCI_OK = 0,
    BH_XHCI_IN_PROGRESS = 1,

    BH_XHCI_ERR_INVALID_ARG = -1,
    BH_XHCI_ERR_ALIGNMENT = -2,
    BH_XHCI_ERR_RESERVED = -3,
    BH_XHCI_ERR_LENGTH = -4,
    BH_XHCI_ERR_TYPE = -5,
    BH_XHCI_ERR_CYCLE = -6,
    BH_XHCI_ERR_ENDPOINT = -7,
    BH_XHCI_ERR_SLOT = -8,
    BH_XHCI_ERR_OVERFLOW = -9,
    BH_XHCI_ERR_RING_FULL = -10,
    BH_XHCI_ERR_RING_EMPTY = -11,
    BH_XHCI_ERR_NOT_FOUND = -12,
    BH_XHCI_ERR_BAD_STATE = -13,
    BH_XHCI_ERR_STALE = -14,
    BH_XHCI_ERR_DUPLICATE = -15,
    BH_XHCI_ERR_UNKNOWN = -16,
    BH_XHCI_ERR_NO_SPACE = -17,
    BH_XHCI_ERR_TIMEOUT = -18,
    BH_XHCI_ERR_CANCELLED = -19,
    BH_XHCI_ERR_DISCONNECTED = -20,
    BH_XHCI_ERR_RESET = -21,
    BH_XHCI_ERR_ADDRESS_DEVICE_REQUIRED = -22,
    BH_XHCI_ERR_EVENT_RING_FULL = -23,
    BH_XHCI_ERR_UNSUPPORTED = -24,
    BH_XHCI_ERR_COMPLETION_CODE = -25,
    BH_XHCI_ERR_DATA_BUFFER = -26,
    BH_XHCI_ERR_BABBLE = -27,
    BH_XHCI_ERR_USB_TRANSACTION = -28,
    BH_XHCI_ERR_TRB = -29,
    BH_XHCI_ERR_STALL = -30,
    BH_XHCI_ERR_RESOURCE = -31,
    BH_XHCI_ERR_NO_SLOTS = -32,
    BH_XHCI_ERR_SLOT_NOT_ENABLED = -33,
    BH_XHCI_ERR_ENDPOINT_NOT_ENABLED = -34,
    BH_XHCI_ERR_PARAMETER = -35,
    BH_XHCI_ERR_CONTEXT_STATE = -36,
    BH_XHCI_ERR_STOPPED = -37,
    BH_XHCI_ERR_ABORTED = -38,
    BH_XHCI_ERR_PROTOCOL = -39,
    BH_XHCI_ERR_IO = -40
} bh_xhci_status_t;

const char *bh_xhci_status_string(bh_xhci_status_t status);
const char *bh_xhci_completion_code_string(uint8_t code);
bool bh_xhci_completion_code_known(uint8_t code);
bh_xhci_status_t bh_xhci_completion_code_to_status(uint8_t code);

/* ------------------------------------------------------------------------- */
/* Compile-time bounds                                                        */
/* ------------------------------------------------------------------------- */

#define BH_XHCI_TRB_BYTES 16u

/* Maximum TRBs in one ring segment (including the Link TRB slot). */
#ifndef BH_XHCI_MAX_RING_TRBS
#define BH_XHCI_MAX_RING_TRBS 1024u
#endif

#ifndef BH_XHCI_MIN_RING_TRBS
#define BH_XHCI_MIN_RING_TRBS 2u
#endif

/* xHCI Transfer Length is 17 bits; the architectural maximum is 64 KiB. */
#define BH_XHCI_MAX_TRANSFER_LENGTH 65536u

/* Event Ring Segment Table bounds (xHCI segment size is 16..4096 TRBs). */
#ifndef BH_XHCI_MAX_EVENT_SEGMENTS
#define BH_XHCI_MAX_EVENT_SEGMENTS 8u
#endif
#define BH_XHCI_EVENT_MIN_SEGMENT_TRBS 16u
#define BH_XHCI_EVENT_MAX_SEGMENT_TRBS 4096u

/* Maximum outstanding transactions accepted by the lifecycle manager. */
#ifndef BH_XHCI_TX_MAX_CAPACITY
#define BH_XHCI_TX_MAX_CAPACITY 256u
#endif

/* xHCI limits. */
#define BH_XHCI_MAX_SLOT_ID 255u
#define BH_XHCI_MAX_ENDPOINT_ID 31u
#define BH_XHCI_MAX_INTERRUPTER_TARGET 1023u

/* ------------------------------------------------------------------------- */
/* Checked little-endian wire helpers                                         */
/* ------------------------------------------------------------------------- */

static inline uint16_t bh_xhci_read_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8));
}

static inline uint32_t bh_xhci_read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint64_t bh_xhci_read_le64(const uint8_t *p)
{
    return (uint64_t)bh_xhci_read_le32(p) |
           ((uint64_t)bh_xhci_read_le32(p + 4u) << 32);
}

static inline void bh_xhci_write_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static inline void bh_xhci_write_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static inline void bh_xhci_write_le64(uint8_t *p, uint64_t v)
{
    bh_xhci_write_le32(p, (uint32_t)(v & 0xFFFFFFFFu));
    bh_xhci_write_le32(p + 4u, (uint32_t)(v >> 32));
}

/* Returns true when [dma, dma + length) fits in 64-bit address space. */
static inline bool bh_xhci_range_ok(uint64_t dma, uint32_t length)
{
    if (length == 0u) {
        return true;
    }
    if (dma == 0u) {
        return false;
    }
    return dma <= (UINT64_MAX - (uint64_t)length) + 1u;
}

/* Returns true when dma is aligned to alignment (power of two, non-zero). */
static inline bool bh_xhci_is_aligned(uint64_t dma, uint32_t alignment)
{
    return alignment != 0u && (dma & (uint64_t)(alignment - 1u)) == 0u;
}

/* ------------------------------------------------------------------------- */
/* Memory-ordering / DMA publication hooks                                    */
/* ------------------------------------------------------------------------- */

/*
 * Optional integration points for a future native DMA/MMIO backend.
 *
 * publish: called after software writes a TRB or event consumer updates state,
 *          before any doorbell/register write that exposes it to the controller.
 * consume: called after software reads a controller-written event/TRB.
 * release: called immediately before publish (release barrier).
 * acquire: called immediately after consume (acquire barrier).
 *
 * A native backend can map these to cache maintenance and memory barriers.
 * A host-only build passes NULL.
 */
typedef struct {
    void (*release)(void *ctx);
    void (*publish)(void *ctx, uint64_t dma_addr, size_t bytes);
    void (*acquire)(void *ctx);
    void (*consume)(void *ctx, uint64_t dma_addr, size_t bytes);
} bh_xhci_mem_hooks_t;

/* ------------------------------------------------------------------------- */
/* Injected monotonic clock                                                   */
/* ------------------------------------------------------------------------- */

typedef struct {
    uint64_t (*now_ns)(void *ctx);
} bh_xhci_clock_ops_t;

/* ------------------------------------------------------------------------- */
/* TRB type codes (xHCI Table 6-91)                                           */
/* ------------------------------------------------------------------------- */

typedef enum {
    BH_XHCI_TRB_NORMAL = 1,
    BH_XHCI_TRB_SETUP_STAGE = 2,
    BH_XHCI_TRB_DATA_STAGE = 3,
    BH_XHCI_TRB_STATUS_STAGE = 4,
    BH_XHCI_TRB_ISOCH = 5,
    BH_XHCI_TRB_LINK = 6,
    BH_XHCI_TRB_NO_OP_TRANSFER = 8,
    BH_XHCI_TRB_ENABLE_SLOT = 9,
    BH_XHCI_TRB_DISABLE_SLOT = 10,
    BH_XHCI_TRB_ADDRESS_DEVICE = 11,
    BH_XHCI_TRB_CONFIGURE_ENDPOINT = 12,
    BH_XHCI_TRB_EVALUATE_CONTEXT = 13,
    BH_XHCI_TRB_RESET_ENDPOINT = 14,
    BH_XHCI_TRB_STOP_ENDPOINT = 15,
    BH_XHCI_TRB_SET_TR_DEQUEUE = 16,
    BH_XHCI_TRB_RESET_DEVICE = 17,
    BH_XHCI_TRB_NO_OP_COMMAND = 23,
    BH_XHCI_TRB_TRANSFER_EVENT = 32,
    BH_XHCI_TRB_COMMAND_COMPLETION_EVENT = 33,
    BH_XHCI_TRB_PORT_STATUS_CHANGE_EVENT = 34
} bh_xhci_trb_type_t;

/* Control component (DW3) common bits. */
#define BH_XHCI_TRB_CYCLE_BIT 0x00000001u
#define BH_XHCI_TRB_ENT_BIT 0x00000002u
#define BH_XHCI_TRB_ISP_BIT 0x00000004u
#define BH_XHCI_TRB_NS_BIT 0x00000008u
#define BH_XHCI_TRB_CH_BIT 0x00000010u
#define BH_XHCI_TRB_IOC_BIT 0x00000020u
#define BH_XHCI_TRB_IDT_BIT 0x00000040u
#define BH_XHCI_TRB_BEI_BIT 0x00000200u
#define BH_XHCI_TRB_TC_BIT 0x00000002u
#define BH_XHCI_TRB_DIR_BIT 0x00010000u
#define BH_XHCI_TRB_BSR_BIT 0x00000200u
#define BH_XHCI_TRB_DC_BIT 0x00000200u
#define BH_XHCI_TRB_TSP_BIT 0x00000200u
#define BH_XHCI_TRB_SP_BIT 0x00800000u

/* ------------------------------------------------------------------------- */
/* Completion codes (xHCI Table 6-90)                                         */
/* ------------------------------------------------------------------------- */

typedef enum {
    BH_XHCI_CC_INVALID = 0,
    BH_XHCI_CC_SUCCESS = 1,
    BH_XHCI_CC_DATA_BUFFER_ERROR = 2,
    BH_XHCI_CC_BABBLE = 3,
    BH_XHCI_CC_USB_TRANSACTION_ERROR = 4,
    BH_XHCI_CC_TRB_ERROR = 5,
    BH_XHCI_CC_STALL_ERROR = 6,
    BH_XHCI_CC_RESOURCE_ERROR = 7,
    BH_XHCI_CC_BANDWIDTH_ERROR = 8,
    BH_XHCI_CC_NO_SLOTS_AVAILABLE = 9,
    BH_XHCI_CC_INVALID_STREAM_TYPE = 10,
    BH_XHCI_CC_SLOT_NOT_ENABLED = 11,
    BH_XHCI_CC_ENDPOINT_NOT_ENABLED = 12,
    BH_XHCI_CC_SHORT_PACKET = 13,
    BH_XHCI_CC_RING_UNDERRUN = 14,
    BH_XHCI_CC_RING_OVERRUN = 15,
    BH_XHCI_CC_VF_EVENT_RING_FULL = 16,
    BH_XHCI_CC_PARAMETER_ERROR = 17,
    BH_XHCI_CC_BANDWIDTH_OVERRUN = 18,
    BH_XHCI_CC_CONTEXT_STATE_ERROR = 19,
    BH_XHCI_CC_NO_PING_RESPONSE = 20,
    BH_XHCI_CC_EVENT_RING_FULL = 21,
    BH_XHCI_CC_INCOMPATIBLE_DEVICE = 22,
    BH_XHCI_CC_MISSED_SERVICE = 23,
    BH_XHCI_CC_COMMAND_RING_STOPPED = 24,
    BH_XHCI_CC_COMMAND_ABORTED = 25,
    BH_XHCI_CC_STOPPED = 26,
    BH_XHCI_CC_STOPPED_LENGTH_INVALID = 27,
    BH_XHCI_CC_STOPPED_SHORT_PACKET = 28,
    BH_XHCI_CC_MAX_EXIT_LATENCY = 29,
    BH_XHCI_CC_ISOCH_BUFFER_OVERRUN = 31,
    BH_XHCI_CC_EVENT_LOST = 32,
    BH_XHCI_CC_UNDEFINED_ERROR = 33,
    BH_XHCI_CC_INVALID_STREAM_ID = 34,
    BH_XHCI_CC_SECONDARY_BANDWIDTH_ERROR = 35,
    BH_XHCI_CC_SPLIT_TRANSACTION_ERROR = 36
} bh_xhci_completion_code_t;

/* ------------------------------------------------------------------------- */
/* Canonical 16-byte TRB wire image                                           */
/* ------------------------------------------------------------------------- */

typedef struct {
    uint8_t bytes[BH_XHCI_TRB_BYTES];
} bh_xhci_trb_t;

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_XHCI_H */
