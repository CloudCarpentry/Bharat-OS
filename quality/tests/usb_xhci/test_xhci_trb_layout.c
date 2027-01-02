// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "xhci_trb.h"

static void expect_bytes(const uint8_t *actual, const uint8_t *expected,
                         size_t len, const char *label)
{
    for (size_t i = 0u; i < len; i++) {
        if (actual[i] != expected[i]) {
            fprintf(stderr, "%s byte %zu: got %02x expected %02x\n", label, i,
                    actual[i], expected[i]);
            assert(false);
        }
    }
}

static void test_normal_layout(void)
{
    const uint8_t expected[16] = {
        0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11,
        0x34, 0x12, 0x46, 0x01, 0x37, 0x06, 0x00, 0x00
    };
    bh_xhci_normal_trb_t in;
    bh_xhci_normal_trb_t out;
    bh_xhci_trb_t trb;

    memset(&in, 0, sizeof(in));
    in.data_buffer = 0x1122334455667788ull;
    in.length = 0x1234u;
    in.td_size = 3u;
    in.interrupter_target = 5u;
    in.ent = true;
    in.isp = true;
    in.chain = true;
    in.ioc = true;
    in.bei = true;
    assert(bh_xhci_trb_encode_normal(&in, 1u, &trb) == BH_XHCI_OK);
    expect_bytes(trb.bytes, expected, 16u, "normal");
    assert(bh_xhci_trb_type(&trb) == BH_XHCI_TRB_NORMAL);
    assert(bh_xhci_trb_cycle(&trb) == 1u);
    assert(bh_xhci_trb_parameter(&trb) == in.data_buffer);
    assert(bh_xhci_trb_status(&trb) == 0x01461234u);
    assert(bh_xhci_trb_control(&trb) == 0x00000637u);
    assert(bh_xhci_trb_decode_normal(&trb, &out) == BH_XHCI_OK);
    assert(out.data_buffer == in.data_buffer);
    assert(out.length == in.length);
    assert(out.td_size == in.td_size);
    assert(out.interrupter_target == in.interrupter_target);
    assert(out.ent && out.isp && out.chain && out.ioc && out.bei);
    assert(!out.ns && !out.idt);
}

static void test_setup_data_status_layout(void)
{
    bh_xhci_setup_stage_trb_t setup_in;
    bh_xhci_setup_stage_trb_t setup_out;
    bh_xhci_data_stage_trb_t data_in;
    bh_xhci_data_stage_trb_t data_out;
    bh_xhci_status_stage_trb_t status_in;
    bh_xhci_status_stage_trb_t status_out;
    bh_xhci_trb_t trb;
    const uint8_t expected_setup[16] = {
        0x80, 0x06, 0x00, 0x01, 0x00, 0x00, 0x08, 0x00,
        0x08, 0x00, 0x80, 0x00, 0x41, 0x08, 0x03, 0x00
    };
    const uint8_t expected_data[16] = {
        0x78, 0x56, 0x34, 0x12, 0x00, 0x00, 0x00, 0x00,
        0x40, 0x00, 0x80, 0x00, 0x04, 0x0C, 0x01, 0x00
    };
    const uint8_t expected_status[16] = {
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0xC0, 0x00, 0x23, 0x10, 0x01, 0x00
    };

    memset(&setup_in, 0, sizeof(setup_in));
    setup_in.setup[0] = 0x80u;
    setup_in.setup[1] = 0x06u;
    setup_in.setup[2] = 0x00u;
    setup_in.setup[3] = 0x01u;
    setup_in.setup[6] = 0x08u;
    setup_in.interrupter_target = 2u;
    setup_in.ioc = false;
    setup_in.trt = (uint8_t)BH_XHCI_TRT_IN;
    assert(bh_xhci_trb_encode_setup_stage(&setup_in, 0u, &trb) == BH_XHCI_OK);
    trb.bytes[12] |= 1u; /* compare as cycle=1 */
    expect_bytes(trb.bytes, expected_setup, 16u, "setup");
    assert(bh_xhci_trb_decode_setup_stage(&trb, &setup_out) == BH_XHCI_OK);
    assert(memcmp(setup_out.setup, setup_in.setup, 8u) == 0);
    assert(setup_out.interrupter_target == 2u);
    assert(setup_out.trt == (uint8_t)BH_XHCI_TRT_IN);
    assert(!setup_out.ioc);

    memset(&data_in, 0, sizeof(data_in));
    data_in.data_buffer = 0x12345678ull;
    data_in.length = 0x40u;
    data_in.interrupter_target = 2u;
    data_in.isp = true;
    data_in.dir_in = true;
    assert(bh_xhci_trb_encode_data_stage(&data_in, 0u, &trb) == BH_XHCI_OK);
    expect_bytes(trb.bytes, expected_data, 16u, "data");
    assert(bh_xhci_trb_decode_data_stage(&trb, &data_out) == BH_XHCI_OK);
    assert(data_out.data_buffer == data_in.data_buffer);
    assert(data_out.length == 0x40u);
    assert(data_out.dir_in);
    assert(data_out.isp);
    assert(!data_out.ioc);
    assert(bh_xhci_trb_type(&trb) == BH_XHCI_TRB_DATA_STAGE);

    memset(&status_in, 0, sizeof(status_in));
    status_in.interrupter_target = 3u;
    status_in.ent = true;
    status_in.ioc = true;
    status_in.dir_in = true;
    assert(bh_xhci_trb_encode_status_stage(&status_in, 1u, &trb) == BH_XHCI_OK);
    expect_bytes(trb.bytes, expected_status, 16u, "status");
    assert(bh_xhci_trb_decode_status_stage(&trb, &status_out) == BH_XHCI_OK);
    assert(status_out.interrupter_target == 3u);
    assert(status_out.ent && status_out.ioc && status_out.dir_in);
    assert(!status_out.chain);
}

static void test_link_and_command_layout(void)
{
    bh_xhci_trb_t trb;
    const uint8_t expected_link[16] = {
        0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x01, 0x03, 0x18, 0x00, 0x00
    };
    const uint8_t expected_enable[16] = {
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x01, 0x24, 0x02, 0x00
    };
    const uint8_t expected_disable[16] = {
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x00, 0x28, 0x00, 0x05
    };
    const uint8_t expected_address[16] = {
        0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00,
        0, 0, 0, 0, 0x01, 0x2E, 0x00, 0x03
    };
    const uint8_t expected_config[16] = {
        0x00, 0x00, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00,
        0, 0, 0, 0, 0x01, 0x30, 0x00, 0x04
    };
    const uint8_t expected_stop[16] = {
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x01, 0x3C, 0x83, 0x02
    };
    const uint8_t expected_reset[16] = {
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x01, 0x3A, 0x03, 0x02
    };
    const uint8_t expected_dequeue[16] = {
        0x01, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00,
        0, 0, 0, 0, 0x01, 0x40, 0x03, 0x01
    };

    bh_xhci_link_trb_t link;
    bh_xhci_link_trb_t link_out;
    bh_xhci_enable_slot_trb_t en;
    bh_xhci_enable_slot_trb_t en_out;
    bh_xhci_disable_slot_trb_t dis;
    bh_xhci_disable_slot_trb_t dis_out;
    bh_xhci_address_device_trb_t addr;
    bh_xhci_address_device_trb_t addr_out;
    bh_xhci_configure_endpoint_trb_t cfg;
    bh_xhci_configure_endpoint_trb_t cfg_out;
    bh_xhci_stop_endpoint_trb_t stop;
    bh_xhci_stop_endpoint_trb_t stop_out;
    bh_xhci_reset_endpoint_trb_t rst;
    bh_xhci_reset_endpoint_trb_t rst_out;
    bh_xhci_set_tr_dequeue_trb_t deque;
    bh_xhci_set_tr_dequeue_trb_t deque_out;

    memset(&link, 0, sizeof(link));
    link.segment_pointer = 0x00100000ull;
    link.interrupter_target = 4u;
    link.tc = true;
    assert(bh_xhci_trb_encode_link(&link, 1u, &trb) == BH_XHCI_OK);
    expect_bytes(trb.bytes, expected_link, 16u, "link");
    assert(bh_xhci_trb_decode_link(&trb, &link_out) == BH_XHCI_OK);
    assert(link_out.segment_pointer == 0x00100000ull);
    assert(link_out.tc && link_out.interrupter_target == 4u);

    memset(&en, 0, sizeof(en));
    en.slot_type = 2u;
    assert(bh_xhci_trb_encode_enable_slot(&en, 1u, &trb) == BH_XHCI_OK);
    expect_bytes(trb.bytes, expected_enable, 16u, "enable");
    assert(bh_xhci_trb_decode_enable_slot(&trb, &en_out) == BH_XHCI_OK);
    assert(en_out.slot_type == 2u);

    memset(&dis, 0, sizeof(dis));
    dis.slot_id = 5u;
    assert(bh_xhci_trb_encode_disable_slot(&dis, 0u, &trb) == BH_XHCI_OK);
    expect_bytes(trb.bytes, expected_disable, 16u, "disable");
    assert(bh_xhci_trb_decode_disable_slot(&trb, &dis_out) == BH_XHCI_OK);
    assert(dis_out.slot_id == 5u);

    memset(&addr, 0, sizeof(addr));
    addr.input_context = 0x200000ull;
    addr.slot_id = 3u;
    addr.bsr = true;
    assert(bh_xhci_trb_encode_address_device(&addr, 1u, &trb) == BH_XHCI_OK);
    expect_bytes(trb.bytes, expected_address, 16u, "address_device");
    assert(bh_xhci_trb_decode_address_device(&trb, &addr_out) == BH_XHCI_OK);
    assert(addr_out.input_context == 0x200000ull);
    assert(addr_out.slot_id == 3u && addr_out.bsr);

    memset(&cfg, 0, sizeof(cfg));
    cfg.input_context = 0x300000ull;
    cfg.slot_id = 4u;
    assert(bh_xhci_trb_encode_configure_endpoint(&cfg, 1u, &trb) == BH_XHCI_OK);
    expect_bytes(trb.bytes, expected_config, 16u, "configure");
    assert(bh_xhci_trb_decode_configure_endpoint(&trb, &cfg_out) == BH_XHCI_OK);
    assert(cfg_out.input_context == 0x300000ull && cfg_out.slot_id == 4u);
    assert(!cfg_out.dc);

    memset(&stop, 0, sizeof(stop));
    stop.slot_id = 2u;
    stop.endpoint_id = 3u;
    stop.suspend = true;
    assert(bh_xhci_trb_encode_stop_endpoint(&stop, 1u, &trb) == BH_XHCI_OK);
    expect_bytes(trb.bytes, expected_stop, 16u, "stop");
    assert(bh_xhci_trb_decode_stop_endpoint(&trb, &stop_out) == BH_XHCI_OK);
    assert(stop_out.slot_id == 2u && stop_out.endpoint_id == 3u);
    assert(stop_out.suspend);

    memset(&rst, 0, sizeof(rst));
    rst.slot_id = 2u;
    rst.endpoint_id = 3u;
    rst.tsp = true;
    assert(bh_xhci_trb_encode_reset_endpoint(&rst, 1u, &trb) == BH_XHCI_OK);
    expect_bytes(trb.bytes, expected_reset, 16u, "reset_endpoint");
    assert(bh_xhci_trb_decode_reset_endpoint(&trb, &rst_out) == BH_XHCI_OK);
    assert(rst_out.slot_id == 2u && rst_out.endpoint_id == 3u && rst_out.tsp);

    memset(&deque, 0, sizeof(deque));
    deque.dequeue_pointer = 0x400000ull;
    deque.dcs = true;
    deque.sct = 0u;
    deque.slot_id = 1u;
    deque.endpoint_id = 3u;
    assert(bh_xhci_trb_encode_set_tr_dequeue(&deque, 1u, &trb) == BH_XHCI_OK);
    expect_bytes(trb.bytes, expected_dequeue, 16u, "set_dequeue");
    assert(bh_xhci_trb_decode_set_tr_dequeue(&trb, &deque_out) == BH_XHCI_OK);
    assert(deque_out.dequeue_pointer == 0x400000ull);
    assert(deque_out.dcs && deque_out.sct == 0u);
    assert(deque_out.slot_id == 1u && deque_out.endpoint_id == 3u);
}

static void test_event_and_erst_layout(void)
{
    bh_xhci_trb_t trb;
    bh_xhci_command_completion_event_t cce;
    bh_xhci_command_completion_event_t cce_out;
    bh_xhci_transfer_event_t te;
    bh_xhci_transfer_event_t te_out;
    bh_xhci_port_status_change_event_t psc;
    bh_xhci_port_status_change_event_t psc_out;
    bh_xhci_erst_entry_t erst;
    bh_xhci_erst_entry_t erst_out;
    uint8_t erst_wire[16];
    const uint8_t expected_cce[16] = {
        0x80, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x34, 0x12, 0x00, 0x01, 0x01, 0x84, 0x00, 0x05
    };
    const uint8_t expected_te[16] = {
        0x40, 0x00, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x10, 0x00, 0x00, 0x0D, 0x01, 0x80, 0x03, 0x02
    };
    const uint8_t expected_psc[16] = {
        0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x01, 0x01, 0x88, 0x00, 0x00
    };
    const uint8_t expected_erst[16] = {
        0x00, 0x00, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
    };

    memset(&cce, 0, sizeof(cce));
    cce.command_trb_pointer = 0x100080ull;
    cce.completion_parameter = 0x1234u;
    cce.completion_code = BH_XHCI_CC_SUCCESS;
    cce.vf_id = 0u;
    cce.slot_id = 5u;
    assert(bh_xhci_trb_encode_command_completion_event(&cce, 1u, &trb) ==
           BH_XHCI_OK);
    expect_bytes(trb.bytes, expected_cce, 16u, "cce");
    assert(bh_xhci_trb_decode_command_completion_event(&trb, &cce_out) ==
           BH_XHCI_OK);
    assert(cce_out.command_trb_pointer == 0x100080ull);
    assert(cce_out.completion_parameter == 0x1234u);
    assert(cce_out.completion_code == BH_XHCI_CC_SUCCESS);
    assert(cce_out.slot_id == 5u && cce_out.vf_id == 0u);

    memset(&te, 0, sizeof(te));
    te.trb_pointer = 0x200040ull;
    te.transfer_length = 0x10u;
    te.completion_code = BH_XHCI_CC_SHORT_PACKET;
    te.endpoint_id = 3u;
    te.slot_id = 2u;
    assert(bh_xhci_trb_encode_transfer_event(&te, 1u, &trb) == BH_XHCI_OK);
    expect_bytes(trb.bytes, expected_te, 16u, "transfer_event");
    assert(bh_xhci_trb_decode_transfer_event(&trb, &te_out) == BH_XHCI_OK);
    assert(te_out.trb_pointer == 0x200040ull);
    assert(te_out.transfer_length == 0x10u);
    assert(te_out.completion_code == BH_XHCI_CC_SHORT_PACKET);
    assert(te_out.endpoint_id == 3u && te_out.slot_id == 2u);
    assert(!te_out.event_data);

    memset(&psc, 0, sizeof(psc));
    psc.port_id = 4u;
    psc.completion_code = BH_XHCI_CC_SUCCESS;
    assert(bh_xhci_trb_encode_port_status_change_event(&psc, 1u, &trb) ==
           BH_XHCI_OK);
    expect_bytes(trb.bytes, expected_psc, 16u, "port_status_change");
    assert(bh_xhci_trb_decode_port_status_change_event(&trb, &psc_out) ==
           BH_XHCI_OK);
    assert(psc_out.port_id == 4u);
    assert(psc_out.completion_code == BH_XHCI_CC_SUCCESS);

    memset(&erst, 0, sizeof(erst));
    erst.segment_base = 0x300000ull;
    erst.trb_count = 16u;
    assert(bh_xhci_erst_entry_encode(&erst, erst_wire) == BH_XHCI_OK);
    expect_bytes(erst_wire, expected_erst, 16u, "erst");
    assert(bh_xhci_erst_entry_decode(erst_wire, &erst_out) == BH_XHCI_OK);
    assert(erst_out.segment_base == 0x300000ull);
    assert(erst_out.trb_count == 16u);
}

static void test_validation_rejections(void)
{
    bh_xhci_trb_t trb;
    bh_xhci_normal_trb_t normal;
    bh_xhci_link_trb_t link;
    bh_xhci_setup_stage_trb_t setup;
    bh_xhci_address_device_trb_t addr;
    bh_xhci_set_tr_dequeue_trb_t deque;
    bh_xhci_transfer_event_t te;
    bh_xhci_command_completion_event_t cce;
    bh_xhci_port_status_change_event_t psc;
    bh_xhci_erst_entry_t erst;
    uint8_t wire[16];

    memset(&normal, 0, sizeof(normal));
    normal.data_buffer = 0x100000ull;
    normal.length = 16u;
    assert(bh_xhci_trb_encode_normal(&normal, 2u, &trb) == BH_XHCI_ERR_CYCLE);
    normal.length = BH_XHCI_MAX_TRANSFER_LENGTH + 1u;
    assert(bh_xhci_trb_encode_normal(&normal, 0u, &trb) == BH_XHCI_ERR_LENGTH);
    normal.length = 16u;
    normal.td_size = 32u;
    assert(bh_xhci_trb_encode_normal(&normal, 0u, &trb) ==
           BH_XHCI_ERR_INVALID_ARG);
    normal.td_size = 0u;
    normal.interrupter_target = 1024u;
    assert(bh_xhci_trb_encode_normal(&normal, 0u, &trb) ==
           BH_XHCI_ERR_INVALID_ARG);
    normal.interrupter_target = 0u;
    normal.data_buffer = 0u;
    assert(bh_xhci_trb_encode_normal(&normal, 0u, &trb) == BH_XHCI_ERR_OVERFLOW);
    normal.data_buffer = UINT64_MAX;
    assert(bh_xhci_trb_encode_normal(&normal, 0u, &trb) == BH_XHCI_ERR_OVERFLOW);
    normal.data_buffer = 0x100000ull;
    assert(bh_xhci_trb_encode_normal(&normal, 0u, &trb) == BH_XHCI_OK);

    /* Reserved control bit (bit 7) rejected on decode. */
    bh_xhci_write_le32(trb.bytes + 12u,
                       bh_xhci_read_le32(trb.bytes + 12u) | 0x80u);
    assert(bh_xhci_trb_decode_normal(&trb, &normal) == BH_XHCI_ERR_RESERVED);
    /* Wrong type rejected. */
    assert(bh_xhci_trb_encode_setup_stage(&(bh_xhci_setup_stage_trb_t){
               .setup = {0}, .trt = 2u}, 0u, &trb) == BH_XHCI_OK);
    assert(bh_xhci_trb_decode_normal(&trb, &normal) == BH_XHCI_ERR_TYPE);

    memset(&setup, 0, sizeof(setup));
    setup.trt = 1u;
    assert(bh_xhci_trb_encode_setup_stage(&setup, 0u, &trb) == BH_XHCI_ERR_TYPE);
    setup.trt = 2u;
    assert(bh_xhci_trb_encode_setup_stage(&setup, 0u, &trb) == BH_XHCI_OK);
    /* Setup length must be 8. */
    bh_xhci_write_le32(trb.bytes + 8u, 7u);
    assert(bh_xhci_trb_decode_setup_stage(&trb, &setup) == BH_XHCI_ERR_LENGTH);
    /* IDT must be set. */
    assert(bh_xhci_trb_encode_setup_stage(&(bh_xhci_setup_stage_trb_t){
               .setup = {0}, .trt = 2u}, 0u, &trb) == BH_XHCI_OK);
    bh_xhci_write_le32(trb.bytes + 12u,
                       bh_xhci_read_le32(trb.bytes + 12u) & ~0x40u);
    assert(bh_xhci_trb_decode_setup_stage(&trb, &setup) ==
           BH_XHCI_ERR_PROTOCOL);

    memset(&link, 0, sizeof(link));
    link.segment_pointer = 0x100008ull;
    assert(bh_xhci_trb_encode_link(&link, 0u, &trb) == BH_XHCI_ERR_ALIGNMENT);
    link.segment_pointer = 0u;
    assert(bh_xhci_trb_encode_link(&link, 0u, &trb) ==
           BH_XHCI_ERR_INVALID_ARG);
    link.segment_pointer = 0x100000ull;
    assert(bh_xhci_trb_encode_link(&link, 0u, &trb) == BH_XHCI_OK);
    bh_xhci_write_le32(trb.bytes + 8u, 1u);
    assert(bh_xhci_trb_decode_link(&trb, &link) == BH_XHCI_ERR_RESERVED);

    memset(&addr, 0, sizeof(addr));
    addr.input_context = 0x200008ull;
    addr.slot_id = 1u;
    assert(bh_xhci_trb_encode_address_device(&addr, 0u, &trb) ==
           BH_XHCI_ERR_ALIGNMENT);
    addr.input_context = 0x200000ull;
    addr.slot_id = 0u;
    assert(bh_xhci_trb_encode_address_device(&addr, 0u, &trb) ==
           BH_XHCI_ERR_SLOT);
    addr.slot_id = 1u;
    assert(bh_xhci_trb_encode_address_device(&addr, 0u, &trb) == BH_XHCI_OK);
    bh_xhci_write_le32(trb.bytes + 12u,
                       bh_xhci_read_le32(trb.bytes + 12u) | 0x2u);
    assert(bh_xhci_trb_decode_address_device(&trb, &addr) ==
           BH_XHCI_ERR_RESERVED);

    memset(&deque, 0, sizeof(deque));
    deque.dequeue_pointer = 0x400000ull;
    deque.slot_id = 1u;
    deque.endpoint_id = 2u;
    deque.sct = 2u;
    assert(bh_xhci_trb_encode_set_tr_dequeue(&deque, 0u, &trb) ==
           BH_XHCI_ERR_INVALID_ARG);
    deque.sct = 0u;
    deque.stream_id = 3u;
    assert(bh_xhci_trb_encode_set_tr_dequeue(&deque, 0u, &trb) ==
           BH_XHCI_ERR_INVALID_ARG);
    deque.stream_id = 0u;
    deque.dequeue_pointer = 0x400004ull;
    assert(bh_xhci_trb_encode_set_tr_dequeue(&deque, 0u, &trb) ==
           BH_XHCI_ERR_ALIGNMENT);
    deque.dequeue_pointer = 0x400000ull;
    assert(bh_xhci_trb_encode_set_tr_dequeue(&deque, 0u, &trb) == BH_XHCI_OK);
    bh_xhci_write_le32(trb.bytes + 8u, 1u << 16u); /* sct==0 but stream != 0 */
    assert(bh_xhci_trb_decode_set_tr_dequeue(&trb, &deque) ==
           BH_XHCI_ERR_INVALID_ARG);

    memset(&te, 0, sizeof(te));
    te.trb_pointer = 0x200040ull;
    te.completion_code = 0u;
    te.endpoint_id = 1u;
    te.slot_id = 1u;
    assert(bh_xhci_trb_encode_transfer_event(&te, 0u, &trb) ==
           BH_XHCI_ERR_COMPLETION_CODE);
    te.completion_code = BH_XHCI_CC_SUCCESS;
    te.endpoint_id = 0u;
    assert(bh_xhci_trb_encode_transfer_event(&te, 0u, &trb) ==
           BH_XHCI_ERR_ENDPOINT);
    te.endpoint_id = 1u;
    te.slot_id = 0u;
    assert(bh_xhci_trb_encode_transfer_event(&te, 0u, &trb) ==
           BH_XHCI_ERR_SLOT);
    te.slot_id = 1u;
    assert(bh_xhci_trb_encode_transfer_event(&te, 0u, &trb) == BH_XHCI_OK);
    bh_xhci_write_le32(trb.bytes + 12u,
                       bh_xhci_read_le32(trb.bytes + 12u) | 0x2u);
    assert(bh_xhci_trb_decode_transfer_event(&trb, &te) ==
           BH_XHCI_ERR_RESERVED);
    assert(bh_xhci_trb_encode_transfer_event(&te, 0u, &trb) == BH_XHCI_OK);
    bh_xhci_write_le32(trb.bytes + 8u, 0u); /* completion code 0 invalid */
    assert(bh_xhci_trb_decode_transfer_event(&trb, &te) ==
           BH_XHCI_ERR_COMPLETION_CODE);

    memset(&cce, 0, sizeof(cce));
    cce.command_trb_pointer = 0x100080ull;
    cce.completion_code = BH_XHCI_CC_SUCCESS;
    assert(bh_xhci_trb_encode_command_completion_event(&cce, 0u, &trb) ==
           BH_XHCI_OK);
    bh_xhci_write_le32(trb.bytes + 12u, bh_xhci_read_le32(trb.bytes + 12u) | 0x2u);
    assert(bh_xhci_trb_decode_command_completion_event(&trb, &cce) ==
           BH_XHCI_ERR_RESERVED);
    cce.command_trb_pointer = 0x100004ull;
    assert(bh_xhci_trb_encode_command_completion_event(&cce, 0u, &trb) ==
           BH_XHCI_ERR_ALIGNMENT);
    memset(&psc, 0, sizeof(psc));
    psc.port_id = 1u;
    psc.completion_code = BH_XHCI_CC_SUCCESS;
    assert(bh_xhci_trb_encode_port_status_change_event(&psc, 0u, &trb) ==
           BH_XHCI_OK);
    bh_xhci_write_le32(trb.bytes, 1u);
    assert(bh_xhci_trb_decode_port_status_change_event(&trb, &psc) ==
           BH_XHCI_ERR_RESERVED);
    psc.port_id = 0u;
    assert(bh_xhci_trb_encode_port_status_change_event(&psc, 0u, &trb) ==
           BH_XHCI_ERR_INVALID_ARG);

    memset(&erst, 0, sizeof(erst));
    erst.segment_base = 0x300008ull;
    erst.trb_count = 16u;
    assert(bh_xhci_erst_entry_encode(&erst, wire) == BH_XHCI_ERR_ALIGNMENT);
    erst.segment_base = 0x300000ull;
    erst.trb_count = 15u;
    assert(bh_xhci_erst_entry_encode(&erst, wire) == BH_XHCI_ERR_LENGTH);
    erst.trb_count = 4097u;
    assert(bh_xhci_erst_entry_encode(&erst, wire) == BH_XHCI_ERR_LENGTH);
    erst.trb_count = 32u;
    erst.segment_base = 0x300FF00ull; /* crosses 64 KiB boundary */
    assert(bh_xhci_erst_entry_encode(&erst, wire) == BH_XHCI_ERR_ALIGNMENT);
    erst.segment_base = 0x300000ull;
    erst.trb_count = 16u;
    assert(bh_xhci_erst_entry_encode(&erst, wire) == BH_XHCI_OK);
    wire[12] = 1u;
    assert(bh_xhci_erst_entry_decode(wire, &erst) == BH_XHCI_ERR_RESERVED);
    wire[12] = 0u;
    wire[10] = 1u;
    assert(bh_xhci_erst_entry_decode(wire, &erst) == BH_XHCI_ERR_RESERVED);
}

static void test_completion_codes(void)
{
    assert(bh_xhci_completion_code_known(BH_XHCI_CC_SUCCESS));
    assert(!bh_xhci_completion_code_known(BH_XHCI_CC_INVALID));
    assert(!bh_xhci_completion_code_known(29u));
    assert(!bh_xhci_completion_code_known(30u));
    assert(!bh_xhci_completion_code_known(37u));
    assert(bh_xhci_completion_code_known(192u));
    assert(bh_xhci_completion_code_to_status(BH_XHCI_CC_SUCCESS) == BH_XHCI_OK);
    assert(bh_xhci_completion_code_to_status(BH_XHCI_CC_SHORT_PACKET) ==
           BH_XHCI_OK);
    assert(bh_xhci_completion_code_to_status(BH_XHCI_CC_STALL_ERROR) ==
           BH_XHCI_ERR_STALL);
    assert(bh_xhci_completion_code_to_status(BH_XHCI_CC_PARAMETER_ERROR) ==
           BH_XHCI_ERR_PARAMETER);
    assert(strcmp(bh_xhci_status_string(BH_XHCI_OK), "OK") == 0);
    assert(strcmp(bh_xhci_completion_code_string(BH_XHCI_CC_STALL_ERROR),
                  "Stall Error") == 0);
    assert(strcmp(bh_xhci_completion_code_string(200u),
                  "Unknown Completion Code") == 0);
}

int main(void)
{
    test_normal_layout();
    test_setup_data_status_layout();
    test_link_and_command_layout();
    test_event_and_erst_layout();
    test_validation_rejections();
    test_completion_codes();
    printf("PASS: test_xhci_trb_layout\n");
    return 0;
}
