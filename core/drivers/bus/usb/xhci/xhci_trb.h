// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_XHCI_TRB_H
#define BHARAT_DRIVER_USB_XHCI_TRB_H

/*
 * Explicit xHCI Transfer Request Block (TRB) encoding and decoding.
 *
 * Every TRB is 16 bytes of little-endian dwords:
 *   DW0/DW1 (bytes 0..7)  : Parameter
 *   DW2     (bytes 8..11) : Status
 *   DW3     (bytes 12..15): Control (C = bit 0, Type = bits 15:10)
 *
 * No packed C structs and no compiler bitfields are used.
 */

#include "xhci.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Common wire accessors. */
uint8_t bh_xhci_trb_type(const bh_xhci_trb_t *trb);
uint8_t bh_xhci_trb_cycle(const bh_xhci_trb_t *trb);
void bh_xhci_trb_set_cycle(bh_xhci_trb_t *trb, uint8_t cycle);
uint64_t bh_xhci_trb_parameter(const bh_xhci_trb_t *trb);
uint32_t bh_xhci_trb_status(const bh_xhci_trb_t *trb);
uint32_t bh_xhci_trb_control(const bh_xhci_trb_t *trb);

/* Transfer Type (TRT) for Setup Stage TRB. */
typedef enum {
    BH_XHCI_TRT_NO_DATA = 0,
    BH_XHCI_TRT_OUT = 2,
    BH_XHCI_TRT_IN = 3
} bh_xhci_trt_t;

/* ----------------------------- Transfer TRBs ----------------------------- */

typedef struct {
    uint64_t data_buffer;
    uint32_t length;
    uint8_t td_size;
    uint16_t interrupter_target;
    bool ent;
    bool isp;
    bool ns;
    bool chain;
    bool ioc;
    bool idt;
    bool bei;
} bh_xhci_normal_trb_t;

typedef struct {
    uint8_t setup[8];
    uint16_t interrupter_target;
    bool ioc;
    uint8_t trt; /* BH_XHCI_TRT_NO_DATA / OUT / IN */
} bh_xhci_setup_stage_trb_t;

typedef struct {
    uint64_t data_buffer;
    uint32_t length;
    uint8_t td_size;
    uint16_t interrupter_target;
    bool ent;
    bool isp;
    bool ns;
    bool chain;
    bool ioc;
    bool idt;
    bool bei;
    bool dir_in;
} bh_xhci_data_stage_trb_t;

typedef struct {
    uint16_t interrupter_target;
    bool ent;
    bool chain;
    bool ioc;
    bool dir_in;
} bh_xhci_status_stage_trb_t;

typedef struct {
    uint64_t segment_pointer;
    uint16_t interrupter_target;
    bool tc;
    bool chain;
    bool ioc;
} bh_xhci_link_trb_t;

bh_xhci_status_t bh_xhci_trb_encode_normal(const bh_xhci_normal_trb_t *in,
                                           uint8_t cycle, bh_xhci_trb_t *out);
bh_xhci_status_t bh_xhci_trb_decode_normal(const bh_xhci_trb_t *in,
                                           bh_xhci_normal_trb_t *out);

bh_xhci_status_t bh_xhci_trb_encode_setup_stage(const bh_xhci_setup_stage_trb_t *in,
                                                uint8_t cycle, bh_xhci_trb_t *out);
bh_xhci_status_t bh_xhci_trb_decode_setup_stage(const bh_xhci_trb_t *in,
                                                bh_xhci_setup_stage_trb_t *out);

bh_xhci_status_t bh_xhci_trb_encode_data_stage(const bh_xhci_data_stage_trb_t *in,
                                               uint8_t cycle, bh_xhci_trb_t *out);
bh_xhci_status_t bh_xhci_trb_decode_data_stage(const bh_xhci_trb_t *in,
                                               bh_xhci_data_stage_trb_t *out);

bh_xhci_status_t bh_xhci_trb_encode_status_stage(const bh_xhci_status_stage_trb_t *in,
                                                 uint8_t cycle, bh_xhci_trb_t *out);
bh_xhci_status_t bh_xhci_trb_decode_status_stage(const bh_xhci_trb_t *in,
                                                 bh_xhci_status_stage_trb_t *out);

bh_xhci_status_t bh_xhci_trb_encode_link(const bh_xhci_link_trb_t *in,
                                         uint8_t cycle, bh_xhci_trb_t *out);
bh_xhci_status_t bh_xhci_trb_decode_link(const bh_xhci_trb_t *in,
                                         bh_xhci_link_trb_t *out);

/* ----------------------------- Command TRBs ------------------------------ */

typedef struct {
    uint8_t slot_type; /* 0..31 */
} bh_xhci_enable_slot_trb_t;

typedef struct {
    uint8_t slot_id; /* 1..255 */
} bh_xhci_disable_slot_trb_t;

typedef struct {
    uint64_t input_context;
    uint8_t slot_id; /* 1..255 */
    bool bsr;
} bh_xhci_address_device_trb_t;

typedef struct {
    uint64_t input_context;
    uint8_t slot_id; /* 1..255 */
    bool dc;
} bh_xhci_configure_endpoint_trb_t;

typedef struct {
    uint8_t slot_id;     /* 1..255 */
    uint8_t endpoint_id; /* DCI 1..31 */
    bool suspend;
} bh_xhci_stop_endpoint_trb_t;

typedef struct {
    uint8_t slot_id;     /* 1..255 */
    uint8_t endpoint_id; /* DCI 1..31 */
    bool tsp;
} bh_xhci_reset_endpoint_trb_t;

typedef struct {
    uint64_t dequeue_pointer; /* 16-byte aligned; low bits are flags */
    uint8_t sct;              /* 0 = TR Dequeue Pointer, 1 = Primary Stream */
    bool dcs;                 /* Dequeue Cycle State */
    uint16_t stream_id;
    uint8_t slot_id;     /* 1..255 */
    uint8_t endpoint_id; /* DCI 1..31 */
} bh_xhci_set_tr_dequeue_trb_t;

bh_xhci_status_t bh_xhci_trb_encode_enable_slot(const bh_xhci_enable_slot_trb_t *in,
                                                uint8_t cycle, bh_xhci_trb_t *out);
bh_xhci_status_t bh_xhci_trb_decode_enable_slot(const bh_xhci_trb_t *in,
                                                bh_xhci_enable_slot_trb_t *out);

bh_xhci_status_t bh_xhci_trb_encode_disable_slot(const bh_xhci_disable_slot_trb_t *in,
                                                 uint8_t cycle, bh_xhci_trb_t *out);
bh_xhci_status_t bh_xhci_trb_decode_disable_slot(const bh_xhci_trb_t *in,
                                                 bh_xhci_disable_slot_trb_t *out);

bh_xhci_status_t bh_xhci_trb_encode_address_device(const bh_xhci_address_device_trb_t *in,
                                                   uint8_t cycle, bh_xhci_trb_t *out);
bh_xhci_status_t bh_xhci_trb_decode_address_device(const bh_xhci_trb_t *in,
                                                   bh_xhci_address_device_trb_t *out);

bh_xhci_status_t bh_xhci_trb_encode_configure_endpoint(const bh_xhci_configure_endpoint_trb_t *in,
                                                       uint8_t cycle, bh_xhci_trb_t *out);
bh_xhci_status_t bh_xhci_trb_decode_configure_endpoint(const bh_xhci_trb_t *in,
                                                       bh_xhci_configure_endpoint_trb_t *out);

bh_xhci_status_t bh_xhci_trb_encode_stop_endpoint(const bh_xhci_stop_endpoint_trb_t *in,
                                                  uint8_t cycle, bh_xhci_trb_t *out);
bh_xhci_status_t bh_xhci_trb_decode_stop_endpoint(const bh_xhci_trb_t *in,
                                                  bh_xhci_stop_endpoint_trb_t *out);

bh_xhci_status_t bh_xhci_trb_encode_reset_endpoint(const bh_xhci_reset_endpoint_trb_t *in,
                                                   uint8_t cycle, bh_xhci_trb_t *out);
bh_xhci_status_t bh_xhci_trb_decode_reset_endpoint(const bh_xhci_trb_t *in,
                                                   bh_xhci_reset_endpoint_trb_t *out);

bh_xhci_status_t bh_xhci_trb_encode_set_tr_dequeue(const bh_xhci_set_tr_dequeue_trb_t *in,
                                                   uint8_t cycle, bh_xhci_trb_t *out);
bh_xhci_status_t bh_xhci_trb_decode_set_tr_dequeue(const bh_xhci_trb_t *in,
                                                   bh_xhci_set_tr_dequeue_trb_t *out);

/* ------------------------------ Event TRBs ------------------------------- */

typedef struct {
    uint64_t command_trb_pointer;
    uint32_t completion_parameter;
    uint8_t completion_code;
    uint8_t vf_id;
    uint8_t slot_id;
} bh_xhci_command_completion_event_t;

typedef struct {
    uint64_t trb_pointer;
    uint32_t transfer_length; /* residual bytes not transferred */
    uint8_t completion_code;
    uint8_t endpoint_id;
    uint8_t slot_id;
    bool event_data;
} bh_xhci_transfer_event_t;

typedef struct {
    uint8_t port_id; /* 1..255 */
    uint8_t completion_code;
} bh_xhci_port_status_change_event_t;

bh_xhci_status_t bh_xhci_trb_encode_command_completion_event(
    const bh_xhci_command_completion_event_t *in, uint8_t cycle, bh_xhci_trb_t *out);
bh_xhci_status_t bh_xhci_trb_decode_command_completion_event(
    const bh_xhci_trb_t *in, bh_xhci_command_completion_event_t *out);

bh_xhci_status_t bh_xhci_trb_encode_transfer_event(
    const bh_xhci_transfer_event_t *in, uint8_t cycle, bh_xhci_trb_t *out);
bh_xhci_status_t bh_xhci_trb_decode_transfer_event(
    const bh_xhci_trb_t *in, bh_xhci_transfer_event_t *out);

bh_xhci_status_t bh_xhci_trb_encode_port_status_change_event(
    const bh_xhci_port_status_change_event_t *in, uint8_t cycle, bh_xhci_trb_t *out);
bh_xhci_status_t bh_xhci_trb_decode_port_status_change_event(
    const bh_xhci_trb_t *in, bh_xhci_port_status_change_event_t *out);

/* ------------------------ Event Ring Segment Table ----------------------- */

typedef struct {
    uint64_t segment_base; /* 64-byte aligned */
    uint16_t trb_count;    /* 16..4096 */
} bh_xhci_erst_entry_t;

bh_xhci_status_t bh_xhci_erst_entry_encode(const bh_xhci_erst_entry_t *in,
                                           uint8_t out[16]);
bh_xhci_status_t bh_xhci_erst_entry_decode(const uint8_t in[16],
                                           bh_xhci_erst_entry_t *out);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_XHCI_TRB_H */
