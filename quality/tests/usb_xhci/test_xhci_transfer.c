// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "xhci_transfer.h"

static void make_setup(bh_usb_setup_packet_t *s, uint8_t reqtype, uint8_t req,
                       uint16_t value, uint16_t index, uint16_t length)
{
    memset(s, 0, sizeof(*s));
    s->bmRequestType = reqtype;
    s->bRequest = req;
    s->wValue = value;
    s->wIndex = index;
    s->wLength = length;
}

static void test_set_address_detection(void)
{
    bh_usb_setup_packet_t s;
    make_setup(&s, 0x00u, 0x05u, 1u, 0u, 0u);
    assert(bh_xhci_setup_is_set_address(&s));
    make_setup(&s, 0x00u, 0x09u, 1u, 0u, 0u);
    assert(!bh_xhci_setup_is_set_address(&s));
    make_setup(&s, 0x80u, 0x05u, 1u, 0u, 0u);
    assert(!bh_xhci_setup_is_set_address(&s));
    assert(!bh_xhci_setup_is_set_address(NULL));
}

static void test_control_in_plan(void)
{
    bh_usb_setup_packet_t s;
    bh_xhci_transfer_plan_t plan;
    bh_xhci_setup_stage_trb_t setup;
    bh_xhci_data_stage_trb_t data;
    bh_xhci_status_stage_trb_t status;
    const uint8_t expected_setup_bytes[8] = {
        0x80, 0x06, 0x00, 0x01, 0x00, 0x00, 0x12, 0x00
    };

    make_setup(&s, 0x80u, 0x06u, 0x0100u, 0x0000u, 18u);
    assert(bh_xhci_prepare_control(&s, 0x500000ull, 18u, 5u, &plan) ==
           BH_XHCI_OK);
    assert(plan.trb_count == 3u);
    assert(plan.has_data);
    assert(plan.dir_in);
    assert(plan.data_length == 18u);

    assert(bh_xhci_trb_type(&plan.trbs[0]) == BH_XHCI_TRB_SETUP_STAGE);
    assert(bh_xhci_trb_type(&plan.trbs[1]) == BH_XHCI_TRB_DATA_STAGE);
    assert(bh_xhci_trb_type(&plan.trbs[2]) == BH_XHCI_TRB_STATUS_STAGE);
    assert(bh_xhci_trb_cycle(&plan.trbs[0]) == 0u);
    assert(bh_xhci_trb_cycle(&plan.trbs[1]) == 0u);
    assert(bh_xhci_trb_cycle(&plan.trbs[2]) == 0u);

    assert(bh_xhci_trb_decode_setup_stage(&plan.trbs[0], &setup) == BH_XHCI_OK);
    assert(memcmp(setup.setup, expected_setup_bytes, 8u) == 0);
    assert(setup.trt == (uint8_t)BH_XHCI_TRT_IN);
    assert(setup.interrupter_target == 5u);
    assert(!setup.ioc);

    assert(bh_xhci_trb_decode_data_stage(&plan.trbs[1], &data) == BH_XHCI_OK);
    assert(data.data_buffer == 0x500000ull);
    assert(data.length == 18u);
    assert(data.dir_in);
    assert(data.interrupter_target == 5u);
    assert(!data.ioc && !data.chain && !data.isp);

    assert(bh_xhci_trb_decode_status_stage(&plan.trbs[2], &status) ==
           BH_XHCI_OK);
    assert(status.interrupter_target == 5u);
    assert(status.ioc);
    assert(status.ent);
    assert(!status.chain);
    assert(!status.dir_in); /* status is OUT for an IN data stage */
}

static void test_control_out_and_no_data(void)
{
    bh_usb_setup_packet_t s;
    bh_xhci_transfer_plan_t plan;
    bh_xhci_setup_stage_trb_t setup;
    bh_xhci_data_stage_trb_t data;
    bh_xhci_status_stage_trb_t status;

    make_setup(&s, 0x21u, 0x09u, 0u, 0u, 8u);
    assert(bh_xhci_prepare_control(&s, 0x600000ull, 8u, 0u, &plan) ==
           BH_XHCI_OK);
    assert(plan.trb_count == 3u);
    assert(plan.has_data && !plan.dir_in);
    assert(bh_xhci_trb_decode_setup_stage(&plan.trbs[0], &setup) == BH_XHCI_OK);
    assert(setup.trt == (uint8_t)BH_XHCI_TRT_OUT);
    assert(bh_xhci_trb_decode_data_stage(&plan.trbs[1], &data) == BH_XHCI_OK);
    assert(!data.dir_in && data.length == 8u);
    assert(bh_xhci_trb_decode_status_stage(&plan.trbs[2], &status) ==
           BH_XHCI_OK);
    assert(status.dir_in); /* status is IN for an OUT data stage */

    make_setup(&s, 0x00u, 0x09u, 1u, 0u, 0u);
    assert(bh_xhci_prepare_control(&s, 0u, 0u, 1u, &plan) == BH_XHCI_OK);
    assert(plan.trb_count == 2u);
    assert(!plan.has_data && !plan.dir_in);
    assert(plan.data_length == 0u);
    assert(bh_xhci_trb_decode_setup_stage(&plan.trbs[0], &setup) == BH_XHCI_OK);
    assert(setup.trt == (uint8_t)BH_XHCI_TRT_NO_DATA);
    assert(setup.interrupter_target == 1u);
    assert(bh_xhci_trb_decode_status_stage(&plan.trbs[1], &status) ==
           BH_XHCI_OK);
    assert(status.dir_in); /* no data stage: status stage is IN */
    assert(status.ioc && status.ent);
}

static void test_control_rejections(void)
{
    bh_usb_setup_packet_t s;
    bh_xhci_transfer_plan_t plan;

    make_setup(&s, 0x00u, 0x05u, 1u, 0u, 0u);
    assert(bh_xhci_prepare_control(&s, 0u, 0u, 0u, &plan) ==
           BH_XHCI_ERR_ADDRESS_DEVICE_REQUIRED);

    make_setup(&s, 0x80u, 0x06u, 0x0100u, 0u, 18u);
    assert(bh_xhci_prepare_control(&s, 0x500000ull, 17u, 0u, &plan) ==
           BH_XHCI_ERR_LENGTH);
    assert(bh_xhci_prepare_control(&s, 0x500000ull, 18u, 1024u, &plan) ==
           BH_XHCI_ERR_INVALID_ARG);
    assert(bh_xhci_prepare_control(&s, 0u, 18u, 0u, &plan) ==
           BH_XHCI_ERR_OVERFLOW);
    assert(bh_xhci_prepare_control(&s, UINT64_MAX, 18u, 0u, &plan) ==
           BH_XHCI_ERR_OVERFLOW);
    assert(bh_xhci_prepare_control(NULL, 0u, 0u, 0u, &plan) ==
           BH_XHCI_ERR_INVALID_ARG);
    assert(bh_xhci_prepare_control(&s, 0x500000ull, 18u, 0u, NULL) ==
           BH_XHCI_ERR_INVALID_ARG);
}

static void test_bulk_and_interrupt(void)
{
    bh_xhci_trb_t trb;
    bh_xhci_normal_trb_t n;

    assert(bh_xhci_prepare_bulk(0x700000ull, 512u, true, 7u, &trb) ==
           BH_XHCI_OK);
    assert(bh_xhci_trb_decode_normal(&trb, &n) == BH_XHCI_OK);
    assert(n.data_buffer == 0x700000ull);
    assert(n.length == 512u);
    assert(n.interrupter_target == 7u);
    assert(n.ioc && n.isp);
    assert(!n.chain && !n.ent && !n.ns && !n.idt && !n.bei);
    assert(bh_xhci_trb_type(&trb) == BH_XHCI_TRB_NORMAL);
    assert(bh_xhci_trb_cycle(&trb) == 0u);

    assert(bh_xhci_prepare_bulk(0x700000ull, 512u, false, 7u, &trb) ==
           BH_XHCI_OK);
    assert(bh_xhci_trb_decode_normal(&trb, &n) == BH_XHCI_OK);
    assert(!n.isp && n.ioc);

    assert(bh_xhci_prepare_bulk(0x700000ull, BH_XHCI_MAX_TRANSFER_LENGTH,
                                false, 0u, &trb) == BH_XHCI_OK);
    assert(bh_xhci_prepare_bulk(0x700000ull, BH_XHCI_MAX_TRANSFER_LENGTH + 1u,
                                false, 0u, &trb) == BH_XHCI_ERR_LENGTH);
    assert(bh_xhci_prepare_bulk(0u, 512u, false, 0u, &trb) ==
           BH_XHCI_ERR_OVERFLOW);
    assert(bh_xhci_prepare_bulk(UINT64_MAX, 64u, false, 0u, &trb) ==
           BH_XHCI_ERR_OVERFLOW);
    assert(bh_xhci_prepare_bulk(0x700000ull, 512u, false, 1024u, &trb) ==
           BH_XHCI_ERR_INVALID_ARG);
    assert(bh_xhci_prepare_bulk(0x700000ull, 512u, false, 0u, NULL) ==
           BH_XHCI_ERR_INVALID_ARG);
    assert(bh_xhci_prepare_bulk(0u, 0u, false, 0u, &trb) == BH_XHCI_OK);

    assert(bh_xhci_prepare_interrupt(0x710000ull, 8u, true, 2u, true, &trb) ==
           BH_XHCI_OK);
    assert(bh_xhci_trb_decode_normal(&trb, &n) == BH_XHCI_OK);
    assert(n.data_buffer == 0x710000ull);
    assert(n.length == 8u);
    assert(n.ioc && n.isp && n.bei);
    assert(bh_xhci_prepare_interrupt(0x710000ull, 8u, false, 2u, false, &trb) ==
           BH_XHCI_OK);
    assert(bh_xhci_trb_decode_normal(&trb, &n) == BH_XHCI_OK);
    assert(!n.isp && !n.bei && n.ioc);
}

static void test_submit_plan_and_rollback(void)
{
    bh_xhci_ring_t ring;
    bh_xhci_trb_t trbs[4];
    uint8_t active[4];
    bh_xhci_ring_config_t cfg;
    bh_xhci_transfer_plan_t plan;
    bh_xhci_td_t td;
    bh_xhci_trb_t bulk;
    bh_usb_setup_packet_t s;
    bh_xhci_td_t bulk_td;

    memset(&cfg, 0, sizeof(cfg));
    cfg.trbs = trbs;
    cfg.slot_active = active;
    cfg.dma_base = 0x100000ull;
    cfg.trb_count = 4u;
    cfg.kind = BH_XHCI_RING_TRANSFER;
    assert(bh_xhci_ring_init(&ring, &cfg) == BH_XHCI_OK);

    make_setup(&s, 0x80u, 0x06u, 0x0100u, 0u, 18u);
    assert(bh_xhci_prepare_control(&s, 0x500000ull, 18u, 1u, &plan) ==
           BH_XHCI_OK);
    assert(bh_xhci_submit_plan(&ring, &plan, &td) == BH_XHCI_OK);
    assert(td.trb_count == 3u);
    assert(td.first_index == 0u);
    assert(td.last_trb_dma == 0x100020ull);
    assert(ring.active_count == 3u);
    assert(ring.wraps == 1u);
    assert(bh_xhci_trb_cycle(&trbs[0]) == 1u);
    assert(bh_xhci_trb_cycle(&trbs[1]) == 1u);
    assert(bh_xhci_trb_cycle(&trbs[2]) == 1u);
    assert(bh_xhci_trb_type(&trbs[0]) == BH_XHCI_TRB_SETUP_STAGE);
    assert(bh_xhci_trb_type(&trbs[1]) == BH_XHCI_TRB_DATA_STAGE);
    assert(bh_xhci_trb_type(&trbs[2]) == BH_XHCI_TRB_STATUS_STAGE);
    assert(bh_xhci_ring_retire_td(&ring, &td) == BH_XHCI_OK);
    assert(bh_xhci_ring_is_empty(&ring));

    /* Submit one bulk TD, then a 3-TRB plan that cannot fit. */
    assert(bh_xhci_prepare_bulk(0x500000ull, 64u, true, 0u, &bulk) ==
           BH_XHCI_OK);
    assert(bh_xhci_ring_submit_trb(&ring, &bulk, &bulk_td) == BH_XHCI_OK);
    uint32_t enqueue_before = ring.enqueue_index;
    uint8_t cycle_before = ring.producer_cycle;
    uint32_t active_before = ring.active_count;
    uint64_t wraps_before = ring.wraps;
    assert(bh_xhci_submit_plan(&ring, &plan, &td) == BH_XHCI_ERR_RING_FULL);
    assert(ring.enqueue_index == enqueue_before);
    assert(ring.producer_cycle == cycle_before);
    assert(ring.active_count == active_before);
    assert(ring.wraps == wraps_before);
    assert(bh_xhci_ring_retire_td(&ring, &bulk_td) == BH_XHCI_OK);
    assert(bh_xhci_ring_is_empty(&ring));
    /* A plan can be submitted once slots are free again. */
    assert(bh_xhci_submit_plan(&ring, &plan, &td) == BH_XHCI_OK);
    assert(bh_xhci_ring_retire_td(&ring, &td) == BH_XHCI_OK);
    assert(bh_xhci_ring_is_empty(&ring));
}

static void test_endpoint_dci(void)
{
    assert(bh_xhci_endpoint_dci(0x00u) == 1u);
    assert(bh_xhci_endpoint_dci(0x80u) == 1u);
    assert(bh_xhci_endpoint_dci(0x01u) == 2u);
    assert(bh_xhci_endpoint_dci(0x81u) == 3u);
    assert(bh_xhci_endpoint_dci(0x02u) == 4u);
    assert(bh_xhci_endpoint_dci(0x82u) == 5u);
    assert(bh_xhci_endpoint_dci(0x0Fu) == 30u);
    assert(bh_xhci_endpoint_dci(0x8Fu) == 31u);
    assert(bh_xhci_endpoint_dci(0x10u) == 0u);
    assert(bh_xhci_endpoint_dci(0x71u) == 0u);
}

int main(void)
{
    test_set_address_detection();
    test_control_in_plan();
    test_control_out_and_no_data();
    test_control_rejections();
    test_bulk_and_interrupt();
    test_submit_plan_and_rollback();
    test_endpoint_dci();
    printf("PASS: test_xhci_transfer\n");
    return 0;
}
