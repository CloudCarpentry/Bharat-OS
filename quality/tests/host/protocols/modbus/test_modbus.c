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
} loopback_ctx_t;

static uint64_t fake_now_ns(void *ctx) {
    return ((loopback_ctx_t *)ctx)->clock_ns;
}

static int fake_send(void *ctx, const uint8_t *buf, size_t len) {
    loopback_ctx_t *lb = (loopback_ctx_t *)ctx;
    lb->last_resp_len = 0u;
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
    }
    return 0;
}

static int fake_recv(void *ctx, uint8_t *buf, size_t max_len, size_t *out_len, uint64_t deadline_ns) {
    loopback_ctx_t *lb = (loopback_ctx_t *)ctx;
    lb->clock_ns += lb->advance_on_recv_ns;
    if (lb->drop_response || lb->clock_ns >= deadline_ns) {
        return -1;
    }
    if (lb->last_resp_len > max_len) {
        return -1;
    }
    memcpy(buf, lb->last_resp, lb->last_resp_len);
    *out_len = lb->last_resp_len;
    return 0;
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
    };
    bh_modbus_client_t client;
    assert(bh_modbus_client_init(&client, mode, &tr, 100000ULL) == BH_MODBUS_OK);

    /* Read all 8 simulated meter input registers (FC 04) */
    uint16_t regs[8] = {0};
    assert(bh_modbus_client_read_regs(&client, 1u, BH_MODBUS_FC_READ_INPUT_REGS, 0u, 8u, regs) == BH_MODBUS_OK);
    assert(regs[0] == 2310u); /* V_dV */
    assert(regs[1] == 5000u); /* I_mA */
    assert(regs[2] == 1155u); /* P_W = 231.0 * 5.0 */
    assert(regs[4] == 4998u); /* Freq_cHz */
    assert(regs[5] == 285u);  /* Temp_dC */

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
    test_server_readonly_and_bounds();
    test_client_end_to_end(BH_MODBUS_MODE_RTU);
    test_client_end_to_end(BH_MODBUS_MODE_TCP);
    printf("PASS: test_modbus (CRC-16, RTU, TCP MBAP, read-only server, timeout, faults)\n");
    return 0;
}
