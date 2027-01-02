// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "xhci_event.h"
#include "xhci_ring.h"
#include "xhci_transaction.h"
#include "xhci_trb.h"
#include "xhci_transfer.h"

static uint32_t next_rng(uint32_t *state)
{
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static void check_decodes(const uint8_t wire[16])
{
    bh_xhci_trb_t trb;
    bh_xhci_normal_trb_t normal;
    bh_xhci_setup_stage_trb_t setup;
    bh_xhci_data_stage_trb_t data;
    bh_xhci_status_stage_trb_t status;
    bh_xhci_link_trb_t link;
    bh_xhci_enable_slot_trb_t en;
    bh_xhci_disable_slot_trb_t dis;
    bh_xhci_address_device_trb_t addr;
    bh_xhci_configure_endpoint_trb_t cfg;
    bh_xhci_stop_endpoint_trb_t stop;
    bh_xhci_reset_endpoint_trb_t rst;
    bh_xhci_set_tr_dequeue_trb_t deque;
    bh_xhci_command_completion_event_t cce;
    bh_xhci_transfer_event_t te;
    bh_xhci_port_status_change_event_t psc;
    bh_xhci_erst_entry_t erst;

    memcpy(trb.bytes, wire, 16u);

    if (bh_xhci_trb_decode_normal(&trb, &normal) == BH_XHCI_OK) {
        assert(normal.length <= BH_XHCI_MAX_TRANSFER_LENGTH);
        assert(normal.td_size <= 31u);
        assert(normal.interrupter_target <= BH_XHCI_MAX_INTERRUPTER_TARGET);
        assert(bh_xhci_trb_type(&trb) == BH_XHCI_TRB_NORMAL);
    }
    if (bh_xhci_trb_decode_setup_stage(&trb, &setup) == BH_XHCI_OK) {
        assert(setup.trt == 0u || setup.trt == 2u || setup.trt == 3u);
        assert(setup.interrupter_target <= BH_XHCI_MAX_INTERRUPTER_TARGET);
        assert(bh_xhci_trb_type(&trb) == BH_XHCI_TRB_SETUP_STAGE);
    }
    if (bh_xhci_trb_decode_data_stage(&trb, &data) == BH_XHCI_OK) {
        assert(data.length <= BH_XHCI_MAX_TRANSFER_LENGTH);
        assert(data.td_size <= 31u);
        assert(data.interrupter_target <= BH_XHCI_MAX_INTERRUPTER_TARGET);
        assert(bh_xhci_trb_type(&trb) == BH_XHCI_TRB_DATA_STAGE);
    }
    if (bh_xhci_trb_decode_status_stage(&trb, &status) == BH_XHCI_OK) {
        assert(status.interrupter_target <= BH_XHCI_MAX_INTERRUPTER_TARGET);
        assert(bh_xhci_trb_type(&trb) == BH_XHCI_TRB_STATUS_STAGE);
    }
    if (bh_xhci_trb_decode_link(&trb, &link) == BH_XHCI_OK) {
        assert(link.segment_pointer != 0u);
        assert((link.segment_pointer & 0xFu) == 0u);
        assert(link.interrupter_target <= BH_XHCI_MAX_INTERRUPTER_TARGET);
        assert(bh_xhci_trb_type(&trb) == BH_XHCI_TRB_LINK);
    }
    if (bh_xhci_trb_decode_enable_slot(&trb, &en) == BH_XHCI_OK) {
        assert(en.slot_type <= 31u);
        assert(bh_xhci_trb_type(&trb) == BH_XHCI_TRB_ENABLE_SLOT);
    }
    if (bh_xhci_trb_decode_disable_slot(&trb, &dis) == BH_XHCI_OK) {
        assert(dis.slot_id != 0u);
        assert(bh_xhci_trb_type(&trb) == BH_XHCI_TRB_DISABLE_SLOT);
    }
    if (bh_xhci_trb_decode_address_device(&trb, &addr) == BH_XHCI_OK) {
        assert(addr.slot_id != 0u);
        assert(addr.input_context != 0u);
        assert((addr.input_context & 0xFu) == 0u);
        assert(bh_xhci_trb_type(&trb) == BH_XHCI_TRB_ADDRESS_DEVICE);
    }
    if (bh_xhci_trb_decode_configure_endpoint(&trb, &cfg) == BH_XHCI_OK) {
        assert(cfg.slot_id != 0u);
        assert(cfg.input_context != 0u);
        assert((cfg.input_context & 0xFu) == 0u);
        assert(bh_xhci_trb_type(&trb) == BH_XHCI_TRB_CONFIGURE_ENDPOINT);
    }
    if (bh_xhci_trb_decode_stop_endpoint(&trb, &stop) == BH_XHCI_OK) {
        assert(stop.slot_id != 0u);
        assert(stop.endpoint_id >= 1u &&
               stop.endpoint_id <= BH_XHCI_MAX_ENDPOINT_ID);
        assert(bh_xhci_trb_type(&trb) == BH_XHCI_TRB_STOP_ENDPOINT);
    }
    if (bh_xhci_trb_decode_reset_endpoint(&trb, &rst) == BH_XHCI_OK) {
        assert(rst.slot_id != 0u);
        assert(rst.endpoint_id >= 1u &&
               rst.endpoint_id <= BH_XHCI_MAX_ENDPOINT_ID);
        assert(bh_xhci_trb_type(&trb) == BH_XHCI_TRB_RESET_ENDPOINT);
    }
    if (bh_xhci_trb_decode_set_tr_dequeue(&trb, &deque) == BH_XHCI_OK) {
        assert(deque.slot_id != 0u);
        assert(deque.endpoint_id >= 1u &&
               deque.endpoint_id <= BH_XHCI_MAX_ENDPOINT_ID);
        assert(deque.dequeue_pointer != 0u);
        assert((deque.dequeue_pointer & 0xFu) == 0u);
        assert(deque.sct <= 1u);
        assert(bh_xhci_trb_type(&trb) == BH_XHCI_TRB_SET_TR_DEQUEUE);
    }
    if (bh_xhci_trb_decode_command_completion_event(&trb, &cce) ==
        BH_XHCI_OK) {
        assert(cce.command_trb_pointer != 0u);
        assert((cce.command_trb_pointer & 0xFu) == 0u);
        assert(bh_xhci_completion_code_known(cce.completion_code));
        assert(bh_xhci_trb_type(&trb) == BH_XHCI_TRB_COMMAND_COMPLETION_EVENT);
    }
    if (bh_xhci_trb_decode_transfer_event(&trb, &te) == BH_XHCI_OK) {
        assert(te.slot_id != 0u);
        assert(te.endpoint_id >= 1u &&
               te.endpoint_id <= BH_XHCI_MAX_ENDPOINT_ID);
        assert(bh_xhci_completion_code_known(te.completion_code));
        if (!te.event_data) {
            assert(te.trb_pointer != 0u);
            assert((te.trb_pointer & 0xFu) == 0u);
        }
        assert(bh_xhci_trb_type(&trb) == BH_XHCI_TRB_TRANSFER_EVENT);
    }
    if (bh_xhci_trb_decode_port_status_change_event(&trb, &psc) ==
        BH_XHCI_OK) {
        assert(psc.port_id != 0u);
        assert(bh_xhci_completion_code_known(psc.completion_code));
        assert(bh_xhci_trb_type(&trb) == BH_XHCI_TRB_PORT_STATUS_CHANGE_EVENT);
    }
    if (bh_xhci_erst_entry_decode(wire, &erst) == BH_XHCI_OK) {
        assert(erst.segment_base != 0u);
        assert((erst.segment_base & 0x3Fu) == 0u);
        assert(erst.trb_count >= BH_XHCI_EVENT_MIN_SEGMENT_TRBS);
        assert(erst.trb_count <= BH_XHCI_EVENT_MAX_SEGMENT_TRBS);
    }
}

static void test_random_wire_decoding(void)
{
    uint32_t rng = 0x13579BDFu;
    for (uint32_t i = 0u; i < 60000u; i++) {
        uint8_t wire[16];
        for (size_t j = 0u; j < 16u; j++) {
            wire[j] = (uint8_t)(next_rng(&rng) & 0xFFu);
        }
        check_decodes(wire);
    }
}

static void test_mutated_valid_trbs(void)
{
    uint32_t rng = 0x2468ACE1u;
    for (uint32_t i = 0u; i < 20000u; i++) {
        bh_xhci_trb_t trb;
        uint32_t choice = next_rng(&rng) % 15u;
        memset(&trb, 0, sizeof(trb));
        switch (choice) {
        case 0u: {
            bh_xhci_normal_trb_t n;
            memset(&n, 0, sizeof(n));
            n.data_buffer = 0x100000ull + ((uint64_t)(next_rng(&rng) & 0xFFFFu) << 4u);
            n.length = next_rng(&rng) % (BH_XHCI_MAX_TRANSFER_LENGTH + 1u);
            n.td_size = (uint8_t)(next_rng(&rng) % 32u);
            n.interrupter_target = (uint16_t)(next_rng(&rng) % 1024u);
            n.ioc = true;
            assert(bh_xhci_trb_encode_normal(&n, 0u, &trb) == BH_XHCI_OK);
            break;
        }
        case 1u: {
            bh_xhci_setup_stage_trb_t s;
            memset(&s, 0, sizeof(s));
            s.setup[0] = (uint8_t)next_rng(&rng);
            s.trt = (uint8_t)((next_rng(&rng) & 1u) ? BH_XHCI_TRT_IN
                                                   : BH_XHCI_TRT_OUT);
            assert(bh_xhci_trb_encode_setup_stage(&s, 0u, &trb) == BH_XHCI_OK);
            break;
        }
        case 2u: {
            bh_xhci_data_stage_trb_t d;
            memset(&d, 0, sizeof(d));
            d.data_buffer = 0x200000ull;
            d.length = next_rng(&rng) % 1024u;
            d.dir_in = (next_rng(&rng) & 1u) != 0u;
            assert(bh_xhci_trb_encode_data_stage(&d, 0u, &trb) == BH_XHCI_OK);
            break;
        }
        case 3u: {
            bh_xhci_status_stage_trb_t s;
            memset(&s, 0, sizeof(s));
            s.ioc = true;
            s.ent = true;
            s.dir_in = (next_rng(&rng) & 1u) != 0u;
            assert(bh_xhci_trb_encode_status_stage(&s, 0u, &trb) == BH_XHCI_OK);
            break;
        }
        case 4u: {
            bh_xhci_link_trb_t l;
            memset(&l, 0, sizeof(l));
            l.segment_pointer = 0x100000ull;
            l.tc = true;
            assert(bh_xhci_trb_encode_link(&l, 0u, &trb) == BH_XHCI_OK);
            break;
        }
        case 5u: {
            bh_xhci_enable_slot_trb_t e;
            memset(&e, 0, sizeof(e));
            e.slot_type = (uint8_t)(next_rng(&rng) % 32u);
            assert(bh_xhci_trb_encode_enable_slot(&e, 0u, &trb) == BH_XHCI_OK);
            break;
        }
        case 6u: {
            bh_xhci_disable_slot_trb_t d;
            memset(&d, 0, sizeof(d));
            d.slot_id = (uint8_t)((next_rng(&rng) % 255u) + 1u);
            assert(bh_xhci_trb_encode_disable_slot(&d, 0u, &trb) == BH_XHCI_OK);
            break;
        }
        case 7u: {
            bh_xhci_address_device_trb_t a;
            memset(&a, 0, sizeof(a));
            a.input_context = 0x300000ull;
            a.slot_id = (uint8_t)((next_rng(&rng) % 255u) + 1u);
            assert(bh_xhci_trb_encode_address_device(&a, 0u, &trb) ==
                   BH_XHCI_OK);
            break;
        }
        case 8u: {
            bh_xhci_configure_endpoint_trb_t c;
            memset(&c, 0, sizeof(c));
            c.input_context = 0x310000ull;
            c.slot_id = (uint8_t)((next_rng(&rng) % 255u) + 1u);
            assert(bh_xhci_trb_encode_configure_endpoint(&c, 0u, &trb) ==
                   BH_XHCI_OK);
            break;
        }
        case 9u: {
            bh_xhci_stop_endpoint_trb_t s;
            memset(&s, 0, sizeof(s));
            s.slot_id = (uint8_t)((next_rng(&rng) % 255u) + 1u);
            s.endpoint_id = (uint8_t)((next_rng(&rng) % 31u) + 1u);
            assert(bh_xhci_trb_encode_stop_endpoint(&s, 0u, &trb) ==
                   BH_XHCI_OK);
            break;
        }
        case 10u: {
            bh_xhci_reset_endpoint_trb_t r;
            memset(&r, 0, sizeof(r));
            r.slot_id = (uint8_t)((next_rng(&rng) % 255u) + 1u);
            r.endpoint_id = (uint8_t)((next_rng(&rng) % 31u) + 1u);
            assert(bh_xhci_trb_encode_reset_endpoint(&r, 0u, &trb) ==
                   BH_XHCI_OK);
            break;
        }
        case 11u: {
            bh_xhci_set_tr_dequeue_trb_t d;
            memset(&d, 0, sizeof(d));
            d.dequeue_pointer = 0x400000ull;
            d.slot_id = (uint8_t)((next_rng(&rng) % 255u) + 1u);
            d.endpoint_id = (uint8_t)((next_rng(&rng) % 31u) + 1u);
            assert(bh_xhci_trb_encode_set_tr_dequeue(&d, 0u, &trb) ==
                   BH_XHCI_OK);
            break;
        }
        case 12u: {
            bh_xhci_command_completion_event_t e;
            memset(&e, 0, sizeof(e));
            e.command_trb_pointer = 0x100000ull;
            e.completion_code = BH_XHCI_CC_SUCCESS;
            e.slot_id = (uint8_t)(next_rng(&rng) & 0xFFu);
            assert(bh_xhci_trb_encode_command_completion_event(&e, 0u, &trb) ==
                   BH_XHCI_OK);
            break;
        }
        case 13u: {
            bh_xhci_transfer_event_t e;
            memset(&e, 0, sizeof(e));
            e.trb_pointer = 0x200000ull;
            e.completion_code = BH_XHCI_CC_SUCCESS;
            e.slot_id = (uint8_t)((next_rng(&rng) % 255u) + 1u);
            e.endpoint_id = (uint8_t)((next_rng(&rng) % 31u) + 1u);
            assert(bh_xhci_trb_encode_transfer_event(&e, 0u, &trb) ==
                   BH_XHCI_OK);
            break;
        }
        default: {
            bh_xhci_port_status_change_event_t p;
            memset(&p, 0, sizeof(p));
            p.port_id = (uint8_t)((next_rng(&rng) % 255u) + 1u);
            p.completion_code = BH_XHCI_CC_SUCCESS;
            assert(bh_xhci_trb_encode_port_status_change_event(&p, 0u, &trb) ==
                   BH_XHCI_OK);
            break;
        }
        }

        /* Flip one random bit; decode must remain memory-safe. */
        uint32_t bit = next_rng(&rng) % 128u;
        trb.bytes[bit / 8u] ^= (uint8_t)(1u << (bit % 8u));
        check_decodes(trb.bytes);
    }
}

static void test_random_ring_and_event_configs(void)
{
    uint32_t rng = 0x55AA1234u;
    static bh_xhci_trb_t trbs[BH_XHCI_MAX_RING_TRBS];
    static uint8_t active[BH_XHCI_MAX_RING_TRBS];
    bh_xhci_ring_t ring;
    static bh_xhci_trb_t ev_storage[4096];
    bh_xhci_event_segment_t segs[BH_XHCI_MAX_EVENT_SEGMENTS];
    bh_xhci_event_segment_t seg;
    bh_xhci_event_ring_t ev_ring;
    bh_xhci_event_t events[4];

    for (uint32_t i = 0u; i < 10000u; i++) {
        bh_xhci_ring_config_t cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.trbs = ((next_rng(&rng) % 16u) == 0u) ? NULL : trbs;
        cfg.slot_active = ((next_rng(&rng) % 16u) == 0u) ? NULL : active;
        cfg.dma_base = ((uint64_t)(next_rng(&rng) & 0xFFFFu) << 16u) |
                       (uint64_t)((next_rng(&rng) % 4u) * 8u);
        cfg.trb_count = next_rng(&rng) % (BH_XHCI_MAX_RING_TRBS + 16u);
        cfg.kind = (bh_xhci_ring_kind_t)(next_rng(&rng) % 3u);
        if (bh_xhci_ring_init(&ring, &cfg) == BH_XHCI_OK) {
            assert(ring.usable == cfg.trb_count - 1u);
            assert(bh_xhci_ring_is_empty(&ring));
            bh_xhci_trb_t trb;
            bh_xhci_normal_trb_t n;
            memset(&n, 0, sizeof(n));
            n.data_buffer = 0x100000ull;
            n.length = 8u;
            assert(bh_xhci_trb_encode_normal(&n, 0u, &trb) == BH_XHCI_OK);
            bh_xhci_td_t td;
            bh_xhci_status_t st = bh_xhci_ring_submit_trb(&ring, &trb, &td);
            assert(st == BH_XHCI_OK || st == BH_XHCI_ERR_TYPE ||
                   st == BH_XHCI_ERR_RING_FULL);
            if (st == BH_XHCI_OK) {
                assert(bh_xhci_ring_retire_td(&ring, &td) == BH_XHCI_OK);
            }
            assert(bh_xhci_ring_reset(&ring) == BH_XHCI_OK);
        }

        memset(segs, 0, sizeof(segs));
        seg.dma_base = ((uint64_t)(next_rng(&rng) & 0xFFFFu) << 16u) |
                       (uint64_t)((next_rng(&rng) % 8u) * 8u);
        seg.storage = ((next_rng(&rng) % 16u) == 0u) ? NULL : ev_storage;
        seg.trb_count = (uint32_t)(next_rng(&rng) % 5000u);
        segs[0] = seg;
        bh_xhci_event_ring_config_t ecfg;
        memset(&ecfg, 0, sizeof(ecfg));
        ecfg.segment_count = next_rng(&rng) % 10u;
        ecfg.segments = segs;
        if (bh_xhci_event_ring_init(&ev_ring, &ecfg) == BH_XHCI_OK) {
            uint32_t count = 99u;
            uint32_t max_events = next_rng(&rng) % 5u;
            assert(bh_xhci_event_ring_poll(&ev_ring, max_events, events,
                                           &count) == BH_XHCI_OK);
            assert(count <= max_events);
            assert(bh_xhci_event_ring_dequeue_pointer(&ev_ring) >=
                   seg.dma_base);
        }
    }
}

static uint64_t g_fake_now_ns = 0u;

static uint64_t fake_now_ns(void *ctx)
{
    (void)ctx;
    return g_fake_now_ns;
}

static void test_random_events_against_manager(void)
{
    uint32_t rng = 0xDEADBEEFu;
    bh_xhci_transaction_t entries[4];
    bh_xhci_tx_manager_t mgr;
    bh_xhci_tx_manager_config_t cfg;
    bh_xhci_clock_ops_t clock;
    bh_xhci_tx_params_t params;
    uint64_t sentinel = 0u;
    uint64_t matched = 0u;
    const uint64_t addr = 0x200000ull;

    memset(&clock, 0, sizeof(clock));
    clock.now_ns = fake_now_ns;
    memset(&cfg, 0, sizeof(cfg));
    cfg.entries = entries;
    cfg.capacity = 4u;
    cfg.clock = &clock;
    assert(bh_xhci_tx_init(&mgr, &cfg) == BH_XHCI_OK);
    memset(&params, 0, sizeof(params));
    params.kind = BH_XHCI_TX_KIND_TRANSFER;
    params.slot_id = 1u;
    params.endpoint_id = 1u;
    params.length = 64u;
    params.buffer_dma = 0x500000ull;
    assert(bh_xhci_tx_begin(&mgr, &params, &sentinel) == BH_XHCI_OK);
    assert(bh_xhci_tx_mark_submitted(&mgr, sentinel, addr) == BH_XHCI_OK);

    for (uint32_t i = 0u; i < 10000u; i++) {
        uint64_t gen = bh_xhci_tx_generation(&mgr);
        uint32_t r = next_rng(&rng);
        if ((r & 1u) == 0u) {
            bh_xhci_transfer_event_t ev;
            memset(&ev, 0, sizeof(ev));
            ev.trb_pointer =
                ((uint64_t)(next_rng(&rng) & 0xFFFFu) << 4u) + 0x100000ull;
            if (ev.trb_pointer == addr) {
                ev.trb_pointer += 16u;
            }
            ev.transfer_length = next_rng(&rng) & 0xFFFFFFu;
            ev.completion_code = (uint8_t)(next_rng(&rng) & 0xFFu);
            ev.slot_id = (uint8_t)(next_rng(&rng) & 0xFFu);
            ev.endpoint_id = (uint8_t)(next_rng(&rng) & 0x1Fu);
            ev.event_data = (next_rng(&rng) & 1u) != 0u;
            if ((next_rng(&rng) % 8u) != 0u) {
                gen = bh_xhci_tx_generation(&mgr);
            } else {
                gen = 0u;
            }
            matched = 0u;
            (void)bh_xhci_tx_on_transfer_event(&mgr, gen, &ev, &matched);
            assert(matched == 0u);
        } else {
            bh_xhci_command_completion_event_t ev;
            memset(&ev, 0, sizeof(ev));
            ev.command_trb_pointer =
                ((uint64_t)(next_rng(&rng) & 0xFFFFu) << 4u) + 0x100000ull;
            ev.completion_parameter = next_rng(&rng) & 0xFFFFFFu;
            ev.completion_code = (uint8_t)(next_rng(&rng) & 0xFFu);
            ev.slot_id = (uint8_t)(next_rng(&rng) & 0xFFu);
            ev.vf_id = (uint8_t)(next_rng(&rng) & 0xFFu);
            matched = 0u;
            (void)bh_xhci_tx_on_command_completion(
                &mgr, bh_xhci_tx_generation(&mgr), &ev, &matched);
            assert(matched == 0u);
        }
        assert(bh_xhci_tx_find(&mgr, sentinel)->state ==
               BH_XHCI_TX_SUBMITTED);
    }
    assert(bh_xhci_tx_on_controller_reset(&mgr) == 1u);
    assert(bh_xhci_tx_release(&mgr, sentinel) == BH_XHCI_OK);
}

int main(void)
{
    test_random_wire_decoding();
    test_mutated_valid_trbs();
    test_random_ring_and_event_configs();
    test_random_events_against_manager();
    printf("PASS: test_xhci_malformed (100000 deterministic malformed inputs)\n");
    return 0;
}
