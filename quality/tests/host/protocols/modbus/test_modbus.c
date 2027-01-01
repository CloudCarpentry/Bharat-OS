#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bharat/stacks/modbus/modbus.h"

/* In-memory loopback transport with controllable monotonic clock and fault injection */
typedef struct {
    bh_modbus_mode_t mode;
    uint8_t server_unit_id;
    bh_modbus_meter_sim_t *sim;
    uint8_t last_resp[BH_MODBUS_TCP_MAX_ADU];
    size_t last_resp_len;
    uint64_t clock_ns;
    uint64_t advance_on_recv_ns;
    bool drop_response;
    bool corrupt_crc;
    bool wrong_tx_id;
    bool wrong_unit_id;
    bool bad_proto_id;
    size_t fragment_size; /* 0: deliver the whole response in one recv */
    size_t resp_pos;
} loopback_ctx_t;

static uint64_t fake_now_ns(void *ctx) {
    return ((loopback_ctx_t *)ctx)->clock_ns;
}

static int fake_send(void *ctx, const uint8_t *buf, size_t len) {
    loopback_ctx_t *lb = (loopback_ctx_t *)ctx;
    lb->last_resp_len = 0u;
    lb->resp_pos = 0u;
    if (lb->drop_response) {
        return 0;
    }

    bh_modbus_pdu_t req = {0};
    bh_modbus_pdu_t resp = {0};
    if (lb->mode == BH_MODBUS_MODE_RTU) {
        uint8_t unit = 0u;
        assert(bh_modbus_rtu_decode(buf, len, &unit, &req) == BH_MODBUS_OK);
        assert(unit == lb->server_unit_id);
        (void)bh_modbus_server_handle_pdu(&lb->sim->map, &req, &resp);
        uint8_t reply_unit = lb->wrong_unit_id ? (uint8_t)(unit + 1u) : unit;
        assert(bh_modbus_rtu_encode(reply_unit, &resp, lb->last_resp, sizeof(lb->last_resp), &lb->last_resp_len) == BH_MODBUS_OK);
        if (lb->corrupt_crc && lb->last_resp_len > 0u) {
            lb->last_resp[lb->last_resp_len - 1u] ^= 0x01u;
        }
    } else {
        bh_modbus_tcp_header_t hdr = {0};
        assert(bh_modbus_tcp_decode(buf, len, &hdr, &req) == BH_MODBUS_OK);
        assert(hdr.unit_id == lb->server_unit_id);
        (void)bh_modbus_server_handle_pdu(&lb->sim->map, &req, &resp);
        uint16_t reply_tx = lb->wrong_tx_id ? (uint16_t)(hdr.transaction_id + 1u) : hdr.transaction_id;
        uint8_t reply_unit = lb->wrong_unit_id ? (uint8_t)(hdr.unit_id + 1u) : hdr.unit_id;
        assert(bh_modbus_tcp_encode(reply_tx, reply_unit, &resp, lb->last_resp, sizeof(lb->last_resp), &lb->last_resp_len) == BH_MODBUS_OK);
        if (lb->bad_proto_id && lb->last_resp_len >= 4u) {
            lb->last_resp[3] = 0x01u;
        }
    }
    return 0;
}

static int fake_recv(void *ctx, uint8_t *buf, size_t max_len, size_t *out_len, uint64_t deadline_ns) {
    loopback_ctx_t *lb = (loopback_ctx_t *)ctx;
    lb->clock_ns += lb->advance_on_recv_ns;
    if (lb->drop_response || lb->clock_ns >= deadline_ns) {
        return -1;
    }
    size_t remaining = lb->last_resp_len - lb->resp_pos;
    size_t chunk = remaining;
    if (lb->fragment_size > 0u && chunk > lb->fragment_size) {
        chunk = lb->fragment_size;
    }
    if (chunk > max_len) {
        return -1;
    }
    if (chunk > 0u) {
        memcpy(buf, lb->last_resp + lb->resp_pos, chunk);
        lb->resp_pos += chunk;
    }
    *out_len = chunk;
    return 0;
}

static void fake_session_invalidate(void *ctx) {
    loopback_ctx_t *lb = (loopback_ctx_t *)ctx;
    lb->last_resp_len = 0u;
    lb->resp_pos = 0u;
}

static void test_crc16_vectors(void) {
    /* Official Modbus RTU framing example: unit=01, fc=03, addr=0000, qty=000A -> CRC=CDC5 (wire: C5 CD) */
    const uint8_t sample[] = {0x01u, 0x03u, 0x00u, 0x00u, 0x00u, 0x0Au};
    assert(bh_modbus_crc16(sample, sizeof(sample)) == 0xCDC5u);
    assert(bh_modbus_crc16(NULL, 0u) == 0xFFFFu);
    assert(bh_modbus_crc16(sample, 0u) == 0xFFFFu);
}

static void test_rtu_framing_and_malformed(void) {
    bh_modbus_pdu_t pdu = {0};
    pdu.fc = BH_MODBUS_FC_READ_HOLDING_REGS;
    bh_modbus_put_be16(pdu.data + 0u, 0x0000u);
    bh_modbus_put_be16(pdu.data + 2u, 0x000Au);
    pdu.data_len = 4u;

    uint8_t frame[BH_MODBUS_RTU_MAX_ADU];
    size_t len = 0u;
    assert(bh_modbus_rtu_encode(0x01u, &pdu, frame, sizeof(frame), &len) == BH_MODBUS_OK);
    assert(len == 8u);
    /* Verify explicit big-endian payload and little-endian CRC bytes (C5 CD) */
    assert(frame[6] == 0xC5u && frame[7] == 0xCDu);

    /* Buffer too small */
    assert(bh_modbus_rtu_encode(0x01u, &pdu, frame, 7u, &len) == BH_MODBUS_ERR_BUFFER_TOO_SMALL);

    /* Decode round-trip */
    uint8_t unit = 0u;
    bh_modbus_pdu_t dec = {0};
    assert(bh_modbus_rtu_decode(frame, len, &unit, &dec) == BH_MODBUS_OK);
    assert(unit == 0x01u && dec.fc == pdu.fc && dec.data_len == pdu.data_len);
    assert(memcmp(dec.data, pdu.data, pdu.data_len) == 0);

    /* Malformed: truncated, oversized, corrupted CRC, bit flip in payload */
    assert(bh_modbus_rtu_decode(frame, 3u, &unit, &dec) == BH_MODBUS_ERR_BAD_LENGTH);
    assert(bh_modbus_rtu_decode(frame, BH_MODBUS_RTU_MAX_ADU + 1u, &unit, &dec) == BH_MODBUS_ERR_BAD_LENGTH);

    frame[7] ^= 0x80u;
    assert(bh_modbus_rtu_decode(frame, len, &unit, &dec) == BH_MODBUS_ERR_BAD_CRC);
    frame[7] ^= 0x80u;

    frame[3] ^= 0x01u;
    assert(bh_modbus_rtu_decode(frame, len, &unit, &dec) == BH_MODBUS_ERR_BAD_CRC);

    /* Oversized PDU data_len rejected on encode */
    pdu.data_len = BH_MODBUS_MAX_PDU_DATA + 1u;
    assert(bh_modbus_rtu_encode(0x01u, &pdu, frame, sizeof(frame), &len) == BH_MODBUS_ERR_BAD_LENGTH);
}

static void test_tcp_mbap_and_malformed(void) {
    bh_modbus_pdu_t pdu = {0};
    pdu.fc = BH_MODBUS_FC_READ_INPUT_REGS;
    bh_modbus_put_be16(pdu.data + 0u, 0x0000u);
    bh_modbus_put_be16(pdu.data + 2u, 0x0004u);
    pdu.data_len = 4u;

    uint8_t frame[BH_MODBUS_TCP_MAX_ADU];
    size_t len = 0u;
    assert(bh_modbus_tcp_encode(0x1234u, 0x07u, &pdu, frame, sizeof(frame), &len) == BH_MODBUS_OK);
    assert(len == 12u);
    assert(frame[0] == 0x12u && frame[1] == 0x34u); /* tx_id BE */
    assert(frame[2] == 0x00u && frame[3] == 0x00u); /* proto_id = 0 */
    assert(frame[4] == 0x00u && frame[5] == 0x06u); /* length = unit(1) + fc(1) + data(4) */
    assert(frame[6] == 0x07u);

    bh_modbus_tcp_header_t hdr = {0};
    bh_modbus_pdu_t dec = {0};
    assert(bh_modbus_tcp_decode(frame, len, &hdr, &dec) == BH_MODBUS_OK);
    assert(hdr.transaction_id == 0x1234u && hdr.protocol_id == 0u && hdr.length == 6u && hdr.unit_id == 0x07u);
    assert(dec.fc == pdu.fc && dec.data_len == 4u && memcmp(dec.data, pdu.data, 4u) == 0);

    /* Non-zero protocol_id rejected */
    frame[3] = 0x01u;
    assert(bh_modbus_tcp_decode(frame, len, &hdr, &dec) == BH_MODBUS_ERR_BAD_PROTO_ID);
    frame[3] = 0x00u;

    /* Mismatched MBAP length rejected */
    frame[5] = 0x05u;
    assert(bh_modbus_tcp_decode(frame, len, &hdr, &dec) == BH_MODBUS_ERR_BAD_LENGTH);
    frame[5] = 0x06u;

    /* Truncated / oversized rejected */
    assert(bh_modbus_tcp_decode(frame, 7u, &hdr, &dec) == BH_MODBUS_ERR_BAD_LENGTH);
    assert(bh_modbus_tcp_decode(frame, BH_MODBUS_TCP_MAX_ADU + 1u, &hdr, &dec) == BH_MODBUS_ERR_BAD_LENGTH);
}

static void test_tcp_stream_assembly(void) {
    bh_modbus_pdu_t pdu = {0};
    pdu.fc = BH_MODBUS_FC_READ_HOLDING_REGS;
    bh_modbus_put_be16(pdu.data + 0u, 0x0010u);
    bh_modbus_put_be16(pdu.data + 2u, 0x0002u);
    pdu.data_len = 4u;

    uint8_t f1[BH_MODBUS_TCP_MAX_ADU];
    uint8_t f2[BH_MODBUS_TCP_MAX_ADU];
    size_t f1_len = 0u;
    size_t f2_len = 0u;
    assert(bh_modbus_tcp_encode(0x0001u, 0x01u, &pdu, f1, sizeof(f1), &f1_len) == BH_MODBUS_OK);
    assert(bh_modbus_tcp_encode(0x0002u, 0x02u, &pdu, f2, sizeof(f2), &f2_len) == BH_MODBUS_OK);

    bh_modbus_tcp_stream_t stream;
    assert(bh_modbus_tcp_stream_init(NULL) == BH_MODBUS_ERR_INVALID_ARG);
    assert(bh_modbus_tcp_stream_init(&stream) == BH_MODBUS_OK);
    bh_modbus_tcp_header_t hdr = {0};
    bh_modbus_pdu_t out = {0};

    /* Partial MBAP header, then one byte at a time through function code and payload. */
    for (size_t i = 0; i < f1_len; i++) {
        assert(bh_modbus_tcp_stream_feed(&stream, f1 + i, 1u) == BH_MODBUS_OK);
        const bh_modbus_status_t st = bh_modbus_tcp_stream_next(&stream, &hdr, &out);
        assert(st == ((i + 1u < f1_len) ? BH_MODBUS_NEED_MORE : BH_MODBUS_OK));
    }
    assert(hdr.transaction_id == 0x0001u && hdr.unit_id == 0x01u && hdr.length == 6u);
    assert(out.fc == pdu.fc && out.data_len == 4u && memcmp(out.data, pdu.data, 4u) == 0);
    assert(stream.frames_emitted == 1u);

    /* Two complete frames delivered together. */
    uint8_t batch[2u * BH_MODBUS_TCP_MAX_ADU];
    memcpy(batch, f1, f1_len);
    memcpy(batch + f1_len, f2, f2_len);
    assert(bh_modbus_tcp_stream_feed(&stream, batch, f1_len + f2_len) == BH_MODBUS_OK);
    assert(bh_modbus_tcp_stream_next(&stream, &hdr, &out) == BH_MODBUS_OK);
    assert(hdr.transaction_id == 0x0001u);
    assert(bh_modbus_tcp_stream_next(&stream, &hdr, &out) == BH_MODBUS_OK);
    assert(hdr.transaction_id == 0x0002u && hdr.unit_id == 0x02u);
    assert(bh_modbus_tcp_stream_next(&stream, &hdr, &out) == BH_MODBUS_NEED_MORE);
    assert(stream.frames_emitted == 3u);
    assert(stream.head == 0u && stream.tail == 0u);

    /* Incomplete trailing frame is preserved across feeds. */
    const size_t split = 5u;
    assert(bh_modbus_tcp_stream_feed(&stream, f1, f1_len) == BH_MODBUS_OK);
    assert(bh_modbus_tcp_stream_feed(&stream, f2, split) == BH_MODBUS_OK);
    assert(bh_modbus_tcp_stream_next(&stream, &hdr, &out) == BH_MODBUS_OK);
    assert(hdr.transaction_id == 0x0001u);
    assert(bh_modbus_tcp_stream_next(&stream, &hdr, &out) == BH_MODBUS_NEED_MORE);
    assert(bh_modbus_tcp_stream_feed(&stream, f2 + split, f2_len - split) == BH_MODBUS_OK);
    assert(bh_modbus_tcp_stream_next(&stream, &hdr, &out) == BH_MODBUS_OK);
    assert(hdr.transaction_id == 0x0002u);
    assert(stream.frames_emitted == 5u);

    /* Bounded buffer: maximum-size frames fit; excess input is refused unchanged. */
    bh_modbus_pdu_t big = {0};
    big.fc = BH_MODBUS_FC_READ_INPUT_REGS;
    for (size_t i = 0; i < BH_MODBUS_MAX_PDU_DATA; i++) {
        big.data[i] = (uint8_t)(i & 0xFFu);
    }
    big.data_len = BH_MODBUS_MAX_PDU_DATA;
    uint8_t big_frame[BH_MODBUS_TCP_MAX_ADU];
    size_t big_len = 0u;
    assert(bh_modbus_tcp_encode(0x0003u, 0x01u, &big, big_frame, sizeof(big_frame), &big_len) == BH_MODBUS_OK);
    assert(big_len == BH_MODBUS_TCP_MAX_ADU);
    assert(bh_modbus_tcp_stream_feed(&stream, big_frame, big_len) == BH_MODBUS_OK);
    assert(bh_modbus_tcp_stream_feed(&stream, big_frame, big_len) == BH_MODBUS_OK);
    assert(bh_modbus_tcp_stream_feed(&stream, big_frame, 1u) == BH_MODBUS_ERR_BUFFER_TOO_SMALL);
    assert(bh_modbus_tcp_stream_next(&stream, &hdr, &out) == BH_MODBUS_OK);
    assert(out.data_len == BH_MODBUS_MAX_PDU_DATA);
    assert(memcmp(out.data, big.data, BH_MODBUS_MAX_PDU_DATA) == 0);
    /* One compaction frees space without losing the pending frame. */
    assert(bh_modbus_tcp_stream_feed(&stream, big_frame, 1u) == BH_MODBUS_OK);
    assert(bh_modbus_tcp_stream_next(&stream, &hdr, &out) == BH_MODBUS_OK);
    assert(hdr.transaction_id == 0x0003u);
    assert(bh_modbus_tcp_stream_next(&stream, &hdr, &out) == BH_MODBUS_NEED_MORE);
    assert(stream.frames_emitted == 7u);
}

static void test_tcp_stream_rejects_malformed(void) {
    bh_modbus_pdu_t pdu = {0};
    pdu.fc = BH_MODBUS_FC_READ_HOLDING_REGS;
    bh_modbus_put_be16(pdu.data + 0u, 0x0000u);
    bh_modbus_put_be16(pdu.data + 2u, 0x000Au);
    pdu.data_len = 4u;

    uint8_t frame[BH_MODBUS_TCP_MAX_ADU];
    size_t len = 0u;
    assert(bh_modbus_tcp_encode(0x0010u, 0x01u, &pdu, frame, sizeof(frame), &len) == BH_MODBUS_OK);

    bh_modbus_tcp_stream_t stream;
    bh_modbus_tcp_header_t hdr = {0};
    bh_modbus_pdu_t out = {0};

    /* Non-zero protocol ID is rejected as soon as the 6-byte header prefix arrives. */
    uint8_t header_prefix[6];
    memcpy(header_prefix, frame, sizeof(header_prefix));
    header_prefix[3] = 0x01u;
    assert(bh_modbus_tcp_stream_init(&stream) == BH_MODBUS_OK);
    assert(bh_modbus_tcp_stream_feed(&stream, header_prefix, sizeof(header_prefix)) == BH_MODBUS_OK);
    assert(bh_modbus_tcp_stream_next(&stream, &hdr, &out) == BH_MODBUS_ERR_BAD_PROTO_ID);
    assert(stream.frames_rejected == 1u && stream.fault == BH_MODBUS_ERR_BAD_PROTO_ID);
    assert(bh_modbus_tcp_stream_feed(&stream, frame, len) == BH_MODBUS_ERR_STREAM_FAULT);
    assert(bh_modbus_tcp_stream_next(&stream, &hdr, &out) == BH_MODBUS_ERR_STREAM_FAULT);
    /* Reset is the only recovery path and clears the fault and counters. */
    assert(bh_modbus_tcp_stream_reset(&stream) == BH_MODBUS_OK);
    assert(stream.fault == BH_MODBUS_OK && stream.frames_rejected == 0u);
    assert(bh_modbus_tcp_stream_feed(&stream, frame, len) == BH_MODBUS_OK);
    assert(bh_modbus_tcp_stream_next(&stream, &hdr, &out) == BH_MODBUS_OK);

    /* Impossible or oversized declared lengths are rejected before the body arrives. */
    const uint16_t bad_lengths[] = {0u, 1u, 255u, 0xFFFFu};
    for (size_t i = 0; i < sizeof(bad_lengths) / sizeof(bad_lengths[0]); i++) {
        uint8_t bad_hdr[6];
        memcpy(bad_hdr, frame, sizeof(bad_hdr));
        bh_modbus_put_be16(bad_hdr + 4u, bad_lengths[i]);
        assert(bh_modbus_tcp_stream_init(&stream) == BH_MODBUS_OK);
        assert(bh_modbus_tcp_stream_feed(&stream, bad_hdr, sizeof(bad_hdr)) == BH_MODBUS_OK);
        assert(bh_modbus_tcp_stream_next(&stream, &hdr, &out) == BH_MODBUS_ERR_BAD_LENGTH);
        assert(stream.frames_rejected == 1u);
        assert(bh_modbus_tcp_stream_feed(&stream, frame, len) == BH_MODBUS_ERR_STREAM_FAULT);
        assert(bh_modbus_tcp_stream_reset(&stream) == BH_MODBUS_OK);
    }

    /* Declared length 254 (total 260) is the largest accepted frame. */
    bh_modbus_pdu_t max_pdu = {0};
    max_pdu.fc = BH_MODBUS_FC_READ_INPUT_REGS;
    max_pdu.data_len = BH_MODBUS_MAX_PDU_DATA;
    uint8_t max_frame[BH_MODBUS_TCP_MAX_ADU];
    size_t max_len = 0u;
    assert(bh_modbus_tcp_encode(0x0011u, 0x01u, &max_pdu, max_frame, sizeof(max_frame), &max_len) == BH_MODBUS_OK);
    assert(max_len == BH_MODBUS_TCP_MAX_ADU);
    assert(bh_modbus_tcp_stream_init(&stream) == BH_MODBUS_OK);
    assert(bh_modbus_tcp_stream_feed(&stream, max_frame, max_len) == BH_MODBUS_OK);
    assert(bh_modbus_tcp_stream_next(&stream, &hdr, &out) == BH_MODBUS_OK);
    assert(hdr.length == 254u && out.data_len == BH_MODBUS_MAX_PDU_DATA);
}

static void test_meter_conversions_and_overflow(void) {
    bh_modbus_meter_sim_t sim;
    bh_modbus_meter_sim_init(&sim, 2310u, 5000u, 4998u, 285);
    assert(sim.map.input_count == BH_MODBUS_METER_INPUT_COUNT);
    assert(sim.input_regs[BH_MODBUS_METER_REG_VOLTAGE_DV] == 2310u); /* 231.0 V */
    assert(sim.input_regs[BH_MODBUS_METER_REG_CURRENT_MA] == 5000u); /* 5.000 A */
    assert(sim.input_regs[BH_MODBUS_METER_REG_APPARENT_VA] == 1155u); /* 231.0 V * 5.0 A */
    assert(sim.input_regs[BH_MODBUS_METER_REG_ACTIVE_W] == 1131u);  /* 1155 VA * 0.98 */
    assert(sim.input_regs[BH_MODBUS_METER_REG_PF_CENTI] == 98u);
    assert(sim.input_regs[BH_MODBUS_METER_REG_FREQ_CHZ] == 4998u);   /* 49.98 Hz */
    assert(sim.input_regs[BH_MODBUS_METER_REG_TEMP_DC] == 285u);    /* 28.5 degC */
    assert(bh_modbus_decode_temp_dc(sim.input_regs[BH_MODBUS_METER_REG_TEMP_DC]) == 285);
    assert(sim.input_regs[BH_MODBUS_METER_REG_STATUS] == BH_MODBUS_METER_STATUS_MAINS_OK);
    assert(sim.input_regs[BH_MODBUS_METER_REG_ENERGY_KWH] == 1234u);
    assert(sim.input_regs[BH_MODBUS_METER_REG_CALC_FLAGS] == 0u);

    /* Signed temperature uses two's-complement encoding and decodes back. */
    bh_modbus_meter_sim_init(&sim, 2300u, 1000u, 5000u, -125);
    assert(sim.input_regs[BH_MODBUS_METER_REG_TEMP_DC] == 0xFF83u);
    assert(bh_modbus_decode_temp_dc(sim.input_regs[BH_MODBUS_METER_REG_TEMP_DC]) == -125);
    assert(bh_modbus_encode_temp_dc(-125) == 0xFF83u);

    /* Different power factor stays consistent with active/apparent power. */
    bh_modbus_meter_sim_init_ex(&sim, 2310u, 5000u, 4998u, 285, 50u);
    assert(sim.input_regs[BH_MODBUS_METER_REG_PF_CENTI] == 50u);
    assert(sim.input_regs[BH_MODBUS_METER_REG_APPARENT_VA] == 1155u);
    assert(sim.input_regs[BH_MODBUS_METER_REG_ACTIVE_W] == 577u); /* 1155 * 0.50 */
    assert(sim.input_regs[BH_MODBUS_METER_REG_CALC_FLAGS] == 0u);

    /* Power factor above 100% clamps and reports the flag. */
    bh_modbus_meter_sim_init_ex(&sim, 2300u, 1000u, 5000u, 200, 150u);
    assert(sim.input_regs[BH_MODBUS_METER_REG_PF_CENTI] == 100u);
    assert((sim.input_regs[BH_MODBUS_METER_REG_CALC_FLAGS] &
            BH_MODBUS_METER_CALC_PF_CLAMPED) != 0u);
    assert(sim.input_regs[BH_MODBUS_METER_REG_APPARENT_VA] == 230u);
    assert(sim.input_regs[BH_MODBUS_METER_REG_ACTIVE_W] == 230u);

    /* Extreme inputs saturate both power registers instead of wrapping. */
    bh_modbus_meter_sim_init(&sim, 0xFFFFu, 0xFFFFu, 5000u, 0);
    assert(sim.input_regs[BH_MODBUS_METER_REG_APPARENT_VA] == 0xFFFFu);
    assert(sim.input_regs[BH_MODBUS_METER_REG_ACTIVE_W] == 0xFFFFu);
    assert(sim.input_regs[BH_MODBUS_METER_REG_CALC_FLAGS] ==
           (BH_MODBUS_METER_CALC_P_SATURATED | BH_MODBUS_METER_CALC_S_SATURATED));
}

static void test_server_readonly_and_bounds(void) {
    bh_modbus_meter_sim_t sim;
    bh_modbus_meter_sim_init(&sim, 2305u, 4200u, 5000u, 315);

    bh_modbus_pdu_t req = {0};
    bh_modbus_pdu_t resp = {0};

    /* Overflowing address + quantity must fail with ILLEGAL_DATA_ADDRESS */
    req.fc = BH_MODBUS_FC_READ_INPUT_REGS;
    req.data_len = 4u;
    bh_modbus_put_be16(req.data + 0u, 0xFFFFu);
    bh_modbus_put_be16(req.data + 2u, 2u);
    assert(bh_modbus_server_handle_pdu(&sim.map, &req, &resp) == BH_MODBUS_ERR_EXCEPTION);
    assert(resp.fc == (BH_MODBUS_FC_READ_INPUT_REGS | BH_MODBUS_FC_EXCEPTION_BIT));
    assert(resp.data[0] == BH_MODBUS_EX_ILLEGAL_DATA_ADDRESS);

    /* Quantity 0 or >125 rejected with ILLEGAL_DATA_VALUE */
    bh_modbus_put_be16(req.data + 0u, 0u);
    bh_modbus_put_be16(req.data + 2u, 0u);
    assert(bh_modbus_server_handle_pdu(&sim.map, &req, &resp) == BH_MODBUS_ERR_EXCEPTION);
    assert(resp.data[0] == BH_MODBUS_EX_ILLEGAL_DATA_VALUE);

    /* Read-only mode rejects write operations with exception 0x01 */
    req.fc = BH_MODBUS_FC_WRITE_SINGLE_REG;
    bh_modbus_put_be16(req.data + 0u, 0u);
    bh_modbus_put_be16(req.data + 2u, 9999u);
    assert(bh_modbus_server_handle_pdu(&sim.map, &req, &resp) == BH_MODBUS_ERR_READ_ONLY);
    assert(resp.fc == (BH_MODBUS_FC_WRITE_SINGLE_REG | BH_MODBUS_FC_EXCEPTION_BIT));
    assert(resp.data[0] == BH_MODBUS_EX_ILLEGAL_FUNCTION);
    assert(sim.holding_regs[0] == 2300u);

    /* Unsupported function code returns exception 0x01 */
    req.fc = 0x55u;
    req.data_len = 0u;
    assert(bh_modbus_server_handle_pdu(&sim.map, &req, &resp) == BH_MODBUS_ERR_EXCEPTION);
    assert(resp.fc == (0x55u | BH_MODBUS_FC_EXCEPTION_BIT));
    assert(resp.data[0] == BH_MODBUS_EX_ILLEGAL_FUNCTION);

    /* Writable map allows write single register and reads back new value */
    sim.map.read_only = false;
    req.fc = BH_MODBUS_FC_WRITE_SINGLE_REG;
    req.data_len = 4u;
    bh_modbus_put_be16(req.data + 0u, 2u);
    bh_modbus_put_be16(req.data + 2u, 500u);
    assert(bh_modbus_server_handle_pdu(&sim.map, &req, &resp) == BH_MODBUS_OK);
    assert(sim.holding_regs[2] == 500u);
}

static void test_client_tcp_fragmented_transport(void) {
    bh_modbus_meter_sim_t sim;
    bh_modbus_meter_sim_init(&sim, 2310u, 5000u, 4998u, 285);

    loopback_ctx_t lb = {
        .mode = BH_MODBUS_MODE_TCP,
        .server_unit_id = 1u,
        .sim = &sim,
        .clock_ns = 1000000ULL,
        .advance_on_recv_ns = 1000ULL,
        .fragment_size = 5u,
    };
    bh_modbus_transport_t tr = {
        .send = fake_send,
        .recv = fake_recv,
        .now_ns = fake_now_ns,
        .ctx = &lb,
        .session_invalidate = fake_session_invalidate,
    };
    bh_modbus_client_t client;
    assert(bh_modbus_client_init(&client, BH_MODBUS_MODE_TCP, &tr, 100000ULL) == BH_MODBUS_OK);

    /* A 25-byte meter response arrives as five 5-byte TCP fragments. */
    uint16_t regs[8] = {0};
    assert(bh_modbus_client_read_regs(&client, 1u, BH_MODBUS_FC_READ_INPUT_REGS, 0u, 8u, regs) == BH_MODBUS_OK);
    assert(regs[0] == 2310u && regs[1] == 5000u && regs[2] == 1131u && regs[4] == 4998u && regs[5] == 285u);
    assert(lb.resp_pos == lb.last_resp_len);
    assert(client.tcp_stream.frames_emitted == 1u);

    /* A malformed response invalidates the session; the next exchange reconnects and succeeds. */
    lb.bad_proto_id = true;
    assert(bh_modbus_client_read_regs(&client, 1u, BH_MODBUS_FC_READ_INPUT_REGS, 0u, 2u, regs) == BH_MODBUS_ERR_BAD_PROTO_ID);
    assert(client.session_faults == 1u);
    lb.bad_proto_id = false;
    assert(bh_modbus_client_read_regs(&client, 1u, BH_MODBUS_FC_READ_INPUT_REGS, 0u, 2u, regs) == BH_MODBUS_OK);
    assert(regs[0] == 2310u && regs[1] == 5000u);

    /* Without session_invalidate, an ambiguous TCP failure fails closed until reset. */
    bh_modbus_transport_t legacy = tr;
    legacy.session_invalidate = NULL;
    bh_modbus_client_t legacy_client;
    assert(bh_modbus_client_init(&legacy_client, BH_MODBUS_MODE_TCP, &legacy, 100000ULL) == BH_MODBUS_OK);
    lb.bad_proto_id = true;
    assert(bh_modbus_client_read_regs(&legacy_client, 1u, BH_MODBUS_FC_READ_INPUT_REGS, 0u, 2u, regs) == BH_MODBUS_ERR_BAD_PROTO_ID);
    lb.bad_proto_id = false;
    assert(bh_modbus_client_read_regs(&legacy_client, 1u, BH_MODBUS_FC_READ_INPUT_REGS, 0u, 2u, regs) == BH_MODBUS_ERR_SESSION_FAULT);
    assert(bh_modbus_client_reset_session(&legacy_client) == BH_MODBUS_OK);
    assert(bh_modbus_client_read_regs(&legacy_client, 1u, BH_MODBUS_FC_READ_INPUT_REGS, 0u, 2u, regs) == BH_MODBUS_OK);
}

static void test_client_end_to_end(bh_modbus_mode_t mode) {
    bh_modbus_meter_sim_t sim;
    bh_modbus_meter_sim_init(&sim, 2310u, 5000u, 4998u, 285);

    loopback_ctx_t lb = {
        .mode = mode,
        .server_unit_id = 1u,
        .sim = &sim,
        .clock_ns = 1000000ULL,
        .advance_on_recv_ns = 5000ULL,
    };
    bh_modbus_transport_t tr = {
        .send = fake_send,
        .recv = fake_recv,
        .now_ns = fake_now_ns,
        .ctx = &lb,
        .session_invalidate = fake_session_invalidate,
    };
    bh_modbus_client_t client;
    assert(bh_modbus_client_init(&client, mode, &tr, 100000ULL) == BH_MODBUS_OK);

    /* Read all 8 simulated meter input registers (FC 04) */
    uint16_t regs[8] = {0};
    assert(bh_modbus_client_read_regs(&client, 1u, BH_MODBUS_FC_READ_INPUT_REGS, 0u, 8u, regs) == BH_MODBUS_OK);
    assert(regs[0] == 2310u); /* V_dV */
    assert(regs[1] == 5000u); /* I_mA */
    assert(regs[2] == 1131u); /* active P_W = apparent 1155 VA * PF 0.98 */
    assert(regs[4] == 4998u); /* Freq_cHz = 49.98 Hz */
    assert(regs[5] == 285u);  /* Temp_dC = 28.5 degC */

    /* Read holding registers (FC 03) */
    uint16_t hregs[4] = {0};
    assert(bh_modbus_client_read_regs(&client, 1u, BH_MODBUS_FC_READ_HOLDING_REGS, 0u, 4u, hregs) == BH_MODBUS_OK);
    assert(hregs[0] == 2300u && hregs[3] == 1u);

    /* Read discrete inputs (FC 02) and coils (FC 01) */
    uint8_t bits[1] = {0};
    assert(bh_modbus_client_read_bits(&client, 1u, BH_MODBUS_FC_READ_DISCRETE_INPUTS, 0u, 8u, bits, sizeof(bits)) == BH_MODBUS_OK);
    assert(bits[0] == 0x01u);
    assert(bh_modbus_client_read_bits(&client, 1u, BH_MODBUS_FC_READ_COILS, 0u, 8u, bits, sizeof(bits)) == BH_MODBUS_OK);
    assert(bits[0] == 0x00u);

    /* Out-of-range read surfaces server exception cleanly */
    assert(bh_modbus_client_read_regs(&client, 1u, BH_MODBUS_FC_READ_INPUT_REGS, 0u, 16u, regs) == BH_MODBUS_ERR_EXCEPTION);
    assert(client.last_exception_code == BH_MODBUS_EX_ILLEGAL_DATA_ADDRESS);

    /* Fault injection: mismatched unit ID */
    lb.wrong_unit_id = true;
    assert(bh_modbus_client_read_regs(&client, 1u, BH_MODBUS_FC_READ_INPUT_REGS, 0u, 2u, regs) == BH_MODBUS_ERR_BAD_UNIT_ID);
    lb.wrong_unit_id = false;

    /* Mode-specific fault injection: CRC corruption (RTU) / wrong tx_id (TCP) */
    if (mode == BH_MODBUS_MODE_RTU) {
        lb.corrupt_crc = true;
        assert(bh_modbus_client_read_regs(&client, 1u, BH_MODBUS_FC_READ_INPUT_REGS, 0u, 2u, regs) == BH_MODBUS_ERR_BAD_CRC);
        lb.corrupt_crc = false;
    } else {
        lb.wrong_tx_id = true;
        assert(bh_modbus_client_read_regs(&client, 1u, BH_MODBUS_FC_READ_INPUT_REGS, 0u, 2u, regs) == BH_MODBUS_ERR_BAD_TX_ID);
        lb.wrong_tx_id = false;
    }

    /* Monotonic clock timeout */
    lb.advance_on_recv_ns = 200000ULL;
    assert(bh_modbus_client_read_regs(&client, 1u, BH_MODBUS_FC_READ_INPUT_REGS, 0u, 2u, regs) == BH_MODBUS_ERR_TIMEOUT);

    /* Dropped response returns transport error before deadline */
    lb.advance_on_recv_ns = 1000ULL;
    lb.drop_response = true;
    assert(bh_modbus_client_read_regs(&client, 1u, BH_MODBUS_FC_READ_INPUT_REGS, 0u, 2u, regs) == BH_MODBUS_ERR_TRANSPORT);
}

int main(void) {
    test_crc16_vectors();
    test_rtu_framing_and_malformed();
    test_tcp_mbap_and_malformed();
    test_tcp_stream_assembly();
    test_tcp_stream_rejects_malformed();
    test_meter_conversions_and_overflow();
    test_server_readonly_and_bounds();
    test_client_end_to_end(BH_MODBUS_MODE_RTU);
    test_client_end_to_end(BH_MODBUS_MODE_TCP);
    test_client_tcp_fragmented_transport();
    printf("PASS: test_modbus (CRC-16, RTU, TCP MBAP, stream assembly, read-only server, timeout, faults)\n");
    return 0;
}
