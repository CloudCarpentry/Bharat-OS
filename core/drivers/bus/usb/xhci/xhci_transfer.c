// SPDX-License-Identifier: MIT
#include "xhci_transfer.h"

bool bh_xhci_setup_is_set_address(const bh_usb_setup_packet_t *setup)
{
    if (setup == NULL) {
        return false;
    }
    return setup->bmRequestType == 0x00u && setup->bRequest == 0x05u &&
           setup->wLength == 0u;
}

static bh_xhci_status_t validate_data(uint64_t dma, uint32_t length)
{
    if (length > BH_XHCI_MAX_TRANSFER_LENGTH) {
        return BH_XHCI_ERR_LENGTH;
    }
    if (length > 0u && !bh_xhci_range_ok(dma, length)) {
        return BH_XHCI_ERR_OVERFLOW;
    }
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_prepare_control(const bh_usb_setup_packet_t *setup,
                                         uint64_t data_dma,
                                         uint16_t length,
                                         uint16_t interrupter_target,
                                         bh_xhci_transfer_plan_t *out_plan)
{
    bh_xhci_setup_stage_trb_t setup_trb;
    bh_xhci_status_stage_trb_t status_trb;
    bh_xhci_data_stage_trb_t data_trb;
    bh_xhci_status_t st;
    bool dir_in;
    bool has_data;
    uint32_t count = 0u;

    if (setup == NULL || out_plan == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if (bh_xhci_setup_is_set_address(setup)) {
        return BH_XHCI_ERR_ADDRESS_DEVICE_REQUIRED;
    }
    if (length != setup->wLength) {
        return BH_XHCI_ERR_LENGTH;
    }
    if (interrupter_target > BH_XHCI_MAX_INTERRUPTER_TARGET) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    has_data = (length > 0u);
    dir_in = (setup->bmRequestType & 0x80u) != 0u;
    if (has_data) {
        if ((setup->bmRequestType & 0x80u) == 0u && dir_in) {
            return BH_XHCI_ERR_PROTOCOL;
        }
        st = validate_data(data_dma, (uint32_t)length);
        if (st != BH_XHCI_OK) {
            return st;
        }
    }

    for (size_t i = 0u; i < sizeof(out_plan->trbs); i++) {
        ((uint8_t *)out_plan)[i] = 0u;
    }
    out_plan->data_length = length;
    out_plan->has_data = has_data;
    out_plan->dir_in = dir_in;

    for (size_t i = 0u; i < 8u; i++) {
        setup_trb.setup[i] = 0u;
    }
    setup_trb.setup[0] = setup->bmRequestType;
    setup_trb.setup[1] = setup->bRequest;
    bh_xhci_write_le16(setup_trb.setup + 2u, setup->wValue);
    bh_xhci_write_le16(setup_trb.setup + 4u, setup->wIndex);
    bh_xhci_write_le16(setup_trb.setup + 6u, setup->wLength);
    setup_trb.interrupter_target = interrupter_target;
    setup_trb.ioc = false;
    setup_trb.trt = has_data
                        ? (dir_in ? (uint8_t)BH_XHCI_TRT_IN
                                  : (uint8_t)BH_XHCI_TRT_OUT)
                        : (uint8_t)BH_XHCI_TRT_NO_DATA;
    st = bh_xhci_trb_encode_setup_stage(&setup_trb, 0u,
                                        &out_plan->trbs[count]);
    if (st != BH_XHCI_OK) {
        return st;
    }
    count++;

    if (has_data) {
        data_trb.data_buffer = data_dma;
        data_trb.length = (uint32_t)length;
        data_trb.td_size = 0u;
        data_trb.interrupter_target = interrupter_target;
        data_trb.ent = false;
        data_trb.isp = false;
        data_trb.ns = false;
        data_trb.chain = false;
        data_trb.ioc = false;
        data_trb.idt = false;
        data_trb.bei = false;
        data_trb.dir_in = dir_in;
        st = bh_xhci_trb_encode_data_stage(&data_trb, 0u,
                                           &out_plan->trbs[count]);
        if (st != BH_XHCI_OK) {
            return st;
        }
        count++;
    }

    status_trb.interrupter_target = interrupter_target;
    status_trb.ent = true;
    status_trb.chain = false;
    status_trb.ioc = true;
    status_trb.dir_in = has_data ? !dir_in : true;
    st = bh_xhci_trb_encode_status_stage(&status_trb, 0u,
                                         &out_plan->trbs[count]);
    if (st != BH_XHCI_OK) {
        return st;
    }
    count++;

    out_plan->trb_count = count;
    return BH_XHCI_OK;
}

static bh_xhci_status_t prepare_normal(uint64_t buffer_dma, uint32_t length,
                                       bool dir_in, uint16_t interrupter_target,
                                       bool bei, bh_xhci_trb_t *out_trb)
{
    bh_xhci_normal_trb_t normal;
    bh_xhci_status_t st;

    if (out_trb == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if (interrupter_target > BH_XHCI_MAX_INTERRUPTER_TARGET) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    st = validate_data(buffer_dma, length);
    if (st != BH_XHCI_OK) {
        return st;
    }
    normal.data_buffer = buffer_dma;
    normal.length = length;
    normal.td_size = 0u;
    normal.interrupter_target = interrupter_target;
    normal.ent = false;
    normal.isp = dir_in;
    normal.ns = false;
    normal.chain = false;
    normal.ioc = true;
    normal.idt = false;
    normal.bei = bei;
    return bh_xhci_trb_encode_normal(&normal, 0u, out_trb);
}

bh_xhci_status_t bh_xhci_prepare_bulk(uint64_t buffer_dma,
                                      uint32_t length,
                                      bool dir_in,
                                      uint16_t interrupter_target,
                                      bh_xhci_trb_t *out_trb)
{
    return prepare_normal(buffer_dma, length, dir_in, interrupter_target, false,
                          out_trb);
}

bh_xhci_status_t bh_xhci_prepare_interrupt(uint64_t buffer_dma,
                                           uint32_t length,
                                           bool dir_in,
                                           uint16_t interrupter_target,
                                           bool block_event_interrupt,
                                           bh_xhci_trb_t *out_trb)
{
    return prepare_normal(buffer_dma, length, dir_in, interrupter_target,
                          block_event_interrupt, out_trb);
}

bh_xhci_status_t bh_xhci_submit_plan(bh_xhci_ring_t *ring,
                                     const bh_xhci_transfer_plan_t *plan,
                                     bh_xhci_td_t *out_td)
{
    bh_xhci_td_builder_t builder;
    bh_xhci_status_t st;

    if (ring == NULL || plan == NULL || out_td == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if (ring->kind != BH_XHCI_RING_TRANSFER) {
        return BH_XHCI_ERR_TYPE;
    }
    if (plan->trb_count == 0u || plan->trb_count > BH_XHCI_CONTROL_MAX_TRBS) {
        return BH_XHCI_ERR_LENGTH;
    }
    st = bh_xhci_td_begin(&builder, ring);
    if (st != BH_XHCI_OK) {
        return st;
    }
    for (uint32_t i = 0u; i < plan->trb_count; i++) {
        st = bh_xhci_td_push(&builder, &plan->trbs[i]);
        if (st != BH_XHCI_OK) {
            bh_xhci_td_abort(&builder);
            return st;
        }
    }
    return bh_xhci_td_commit(&builder, out_td);
}

uint8_t bh_xhci_endpoint_dci(uint8_t endpoint_address)
{
    uint8_t number;
    if ((endpoint_address & 0x70u) != 0u) {
        return 0u;
    }
    number = (uint8_t)(endpoint_address & 0x0Fu);
    if (number == 0u) {
        return 1u; /* control endpoint 0 */
    }
    if ((endpoint_address & 0x80u) != 0u) {
        return (uint8_t)((number * 2u) + 1u);
    }
    return (uint8_t)(number * 2u);
}
