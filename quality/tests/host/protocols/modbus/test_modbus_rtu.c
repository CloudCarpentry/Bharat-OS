#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bharat/stacks/modbus/energy_monitor.h"

/* ------------------------------------------------------------------------- */
/* Deterministic RTU stream assembly tests (injected monotonic clock)        */
/* ------------------------------------------------------------------------- */

static size_t encode_read_inputs(uint8_t unit,
                                 uint8_t *frame,
                                 size_t cap,
                                 uint16_t start,
                                 uint16_t qty) {
    bh_modbus_pdu_t req = {0};
    req.fc = BH_MODBUS_FC_READ_INPUT_REGS;
    bh_modbus_put_be16(req.data + 0u, start);
    bh_modbus_put_be16(req.data + 2u, qty);
    req.data_len = 4u;
    size_t len = 0u;
    assert(bh_modbus_rtu_encode(unit, &req, frame, cap, &len) == BH_MODBUS_OK);
    return len;
}

static void test_timing_rules(void) {
    bh_modbus_rtu_timing_t t;
    bh_modbus_rtu_config_t c = {9600u, BH_MODBUS_PARITY_NONE, 1u};
    assert(bh_modbus_rtu_timing(&c, &t) == BH_MODBUS_OK);
    /* 9600 8N1: 10 bits/char; t1.5 = 1.5e9*10/9600 = 1562500 ns,
     * t3.5 = 3.5e9*10/9600 = 3645833.33 -> ceil 3645834 ns. */
    assert(t.t15_ns == 1562500ULL);
    assert(t.t35_ns == 3645834ULL);

    c = (bh_modbus_rtu_config_t){9600u, BH_MODBUS_PARITY_EVEN, 2u};
    assert(bh_modbus_rtu_timing(&c, &t) == BH_MODBUS_OK);
    /* 8E2: 1 + 8 + 1 + 2 = 12 bits/char. */
    assert(t.t15_ns == 1875000ULL);
    assert(t.t35_ns == 4375000ULL);

    c = (bh_modbus_rtu_config_t){19200u, BH_MODBUS_PARITY_ODD, 1u};
    assert(bh_modbus_rtu_timing(&c, &t) == BH_MODBUS_OK);
    assert(t.t15_ns == (1500000000ULL * 11ULL + 19199ULL) / 19200ULL);
    assert(t.t35_ns == (3500000000ULL * 11ULL + 19199ULL) / 19200ULL);

    /* Above 19200 bps the specification fixes t1.5=750us and t3.5=1750us. */
    c = (bh_modbus_rtu_config_t){115200u, BH_MODBUS_PARITY_NONE, 1u};
    assert(bh_modbus_rtu_timing(&c, &t) == BH_MODBUS_OK);
    assert(t.t15_ns == 750000ULL && t.t35_ns == 1750000ULL);
    c = (bh_modbus_rtu_config_t){BH_MODBUS_RTU_MAX_BAUD, BH_MODBUS_PARITY_EVEN, 2u};
    assert(bh_modbus_rtu_timing(&c, &t) == BH_MODBUS_OK);
    assert(t.t15_ns == 750000ULL && t.t35_ns == 1750000ULL);

    /* Invalid configurations fail closed. */
    c = (bh_modbus_rtu_config_t){0u, BH_MODBUS_PARITY_NONE, 1u};
    assert(bh_modbus_rtu_timing(&c, &t) == BH_MODBUS_ERR_INVALID_ARG);
    c = (bh_modbus_rtu_config_t){BH_MODBUS_RTU_MAX_BAUD + 1u, BH_MODBUS_PARITY_NONE, 1u};
    assert(bh_modbus_rtu_timing(&c, &t) == BH_MODBUS_ERR_INVALID_ARG);
    c = (bh_modbus_rtu_config_t){9600u, BH_MODBUS_PARITY_NONE, 0u};
    assert(bh_modbus_rtu_timing(&c, &t) == BH_MODBUS_ERR_INVALID_ARG);
    c = (bh_modbus_rtu_config_t){9600u, BH_MODBUS_PARITY_NONE, 3u};
    assert(bh_modbus_rtu_timing(&c, &t) == BH_MODBUS_ERR_INVALID_ARG);
    c = (bh_modbus_rtu_config_t){9600u, (bh_modbus_rtu_parity_t)3, 1u};
    assert(bh_modbus_rtu_timing(&c, &t) == BH_MODBUS_ERR_INVALID_ARG);
    assert(bh_modbus_rtu_timing(NULL, &t) == BH_MODBUS_ERR_INVALID_ARG);
    assert(bh_modbus_rtu_timing(&c, NULL) == BH_MODBUS_ERR_INVALID_ARG);
}

static void test_stream_valid_partial_back_to_back(void) {
    bh_modbus_rtu_stream_t s;
    bh_modbus_rtu_config_t cfg = {9600u, BH_MODBUS_PARITY_NONE, 1u};
    assert(bh_modbus_rtu_stream_init(&s, &cfg) == BH_MODBUS_OK);
    const uint64_t t15 = s.timing.t15_ns;
    const uint64_t t35 = s.timing.t35_ns;

    uint8_t f1[64];
    const size_t f1_len = encode_read_inputs(1u, f1, sizeof(f1), 0u, 10u);
    uint8_t f2[64];
    const size_t f2_len = encode_read_inputs(2u, f2, sizeof(f2), 0u, 1u);

    /* Byte-by-byte partial feed with inter-character gap <= t1.5. */
    uint64_t now = 1000000ULL;
    for (size_t i = 0; i < f1_len; i++) {
        assert(bh_modbus_rtu_stream_feed(&s, &f1[i], 1u, now) == BH_MODBUS_OK);
        now += t15; /* exactly t1.5 is allowed (strictly greater rejects) */
    }
    uint8_t unit = 0u;
    bh_modbus_pdu_t pdu = {0};
    const uint64_t last_byte_ns = now - t15; /* time of the final byte */
    assert(bh_modbus_rtu_stream_next(&s, &unit, &pdu) == BH_MODBUS_NEED_MORE);
    assert(bh_modbus_rtu_stream_advance(&s, last_byte_ns + t35 - 1u) == BH_MODBUS_OK);
    assert(bh_modbus_rtu_stream_next(&s, &unit, &pdu) == BH_MODBUS_NEED_MORE);
    assert(bh_modbus_rtu_stream_advance(&s, last_byte_ns + t35) == BH_MODBUS_OK);
    assert(bh_modbus_rtu_stream_next(&s, &unit, &pdu) == BH_MODBUS_OK);
    assert(unit == 1u && pdu.fc == BH_MODBUS_FC_READ_INPUT_REGS);
    assert(pdu.data_len == 4u);
    assert(s.frames_emitted == 1u && s.frames_rejected == 0u);

    /* Back-to-back complete frames separated by exactly t3.5. */
    const uint64_t t0 = 50000000ULL;
    assert(bh_modbus_rtu_stream_feed(&s, f1, f1_len, t0) == BH_MODBUS_OK);
    const uint64_t t1 = t0 + t35;
    size_t off = 0u;
    while (off < f2_len) {
        assert(bh_modbus_rtu_stream_feed(&s, f2 + off, f2_len - off, t1) == BH_MODBUS_OK);
        off = f2_len;
    }
    assert(bh_modbus_rtu_stream_next(&s, &unit, &pdu) == BH_MODBUS_OK);
    assert(unit == 1u);
    assert(bh_modbus_rtu_stream_advance(&s, t1 + t35) == BH_MODBUS_OK);
    assert(bh_modbus_rtu_stream_next(&s, &unit, &pdu) == BH_MODBUS_OK);
    assert(unit == 2u && pdu.data_len == 4u);
    assert(s.frames_emitted == 3u);

    /* Multiple frames fed in a single large read, delimited by timing. */
    assert(bh_modbus_rtu_stream_feed(&s, f1, f1_len, t1 + 2u * t35) == BH_MODBUS_OK);
    /* Feeding frame 2 at the same instant would merge them (no silence):
     * that is one corrupt frame, not two valid frames. */
    assert(bh_modbus_rtu_stream_feed(&s, f2, f2_len, t1 + 2u * t35) == BH_MODBUS_OK);
    const uint64_t emitted_before = s.frames_emitted;
    const uint64_t rejected_before = s.frames_rejected;
    assert(bh_modbus_rtu_stream_advance(&s, t1 + 3u * t35) == BH_MODBUS_OK);
    assert(bh_modbus_rtu_stream_next(&s, &unit, &pdu) != BH_MODBUS_OK);
    assert(s.frames_emitted == emitted_before);
    assert(s.frames_rejected == rejected_before + 1u);
}

static void test_stream_crc_unit_truncated_noise(void) {
    bh_modbus_rtu_stream_t s;
    bh_modbus_rtu_config_t cfg = {115200u, BH_MODBUS_PARITY_NONE, 1u};
    assert(bh_modbus_rtu_stream_init(&s, &cfg) == BH_MODBUS_OK);
    const uint64_t t35 = s.timing.t35_ns;
    uint8_t frame[64];
    const size_t flen = encode_read_inputs(1u, frame, sizeof(frame), 0u, 10u);
    uint8_t unit = 0u;
    bh_modbus_pdu_t pdu = {0};

    /* Invalid CRC: rejected, not latched; next valid frame recovers. */
    uint8_t bad[64];
    memcpy(bad, frame, flen);
    bad[flen - 1u] ^= 0x5Au;
    assert(bh_modbus_rtu_stream_feed(&s, bad, flen, 1000000ULL) == BH_MODBUS_OK);
    assert(bh_modbus_rtu_stream_advance(&s, 1000000ULL + t35) == BH_MODBUS_OK);
    assert(bh_modbus_rtu_stream_next(&s, &unit, &pdu) == BH_MODBUS_ERR_BAD_CRC);
    assert(s.crc_errors == 1u && s.frames_rejected == 1u);

    uint64_t t = 1000000ULL + 2u * t35;
    assert(bh_modbus_rtu_stream_feed(&s, frame, flen, t) == BH_MODBUS_OK);
    assert(bh_modbus_rtu_stream_advance(&s, t + t35) == BH_MODBUS_OK);
    assert(bh_modbus_rtu_stream_next(&s, &unit, &pdu) == BH_MODBUS_OK);
    assert(unit == 1u && pdu.data_len == 4u);

    /* Truncated frame (>= 4 bytes): finalized at t3.5 and rejected by CRC. */
    t += 2u * t35;
    assert(bh_modbus_rtu_stream_feed(&s, frame, flen - 2u, t) == BH_MODBUS_OK);
    assert(bh_modbus_rtu_stream_advance(&s, t + t35) == BH_MODBUS_OK);
    assert(bh_modbus_rtu_stream_next(&s, &unit, &pdu) == BH_MODBUS_ERR_BAD_CRC);
    assert(s.crc_errors == 2u);

    /* Truncated frame below minimum RTU ADU (4 bytes): rejected as length. */
    t += 2u * t35;
    assert(bh_modbus_rtu_stream_feed(&s, frame, 2u, t) == BH_MODBUS_OK);
    assert(bh_modbus_rtu_stream_advance(&s, t + t35) == BH_MODBUS_OK);
    assert(bh_modbus_rtu_stream_next(&s, &unit, &pdu) == BH_MODBUS_ERR_BAD_LENGTH);
    assert(s.length_errors == 1u);

    /* Noise burst then recovery. */
    const uint8_t noise[5] = {0xDEu, 0xADu, 0xBEu, 0xEFu, 0x00u};
    t += 2u * t35;
    assert(bh_modbus_rtu_stream_feed(&s, noise, sizeof(noise), t) == BH_MODBUS_OK);
    assert(bh_modbus_rtu_stream_advance(&s, t + t35) == BH_MODBUS_OK);
    assert(bh_modbus_rtu_stream_next(&s, &unit, &pdu) != BH_MODBUS_OK);
    t += 2u * t35;
    assert(bh_modbus_rtu_stream_feed(&s, frame, flen, t) == BH_MODBUS_OK);
    assert(bh_modbus_rtu_stream_advance(&s, t + t35) == BH_MODBUS_OK);
    assert(bh_modbus_rtu_stream_next(&s, &unit, &pdu) == BH_MODBUS_OK);
    assert(unit == 1u);
}

static void test_stream_invalid_interchar_timing(void) {
    bh_modbus_rtu_stream_t s;
    bh_modbus_rtu_config_t cfg = {9600u, BH_MODBUS_PARITY_NONE, 1u};
    assert(bh_modbus_rtu_stream_init(&s, &cfg) == BH_MODBUS_OK);
    const uint64_t t15 = s.timing.t15_ns;
    const uint64_t t35 = s.timing.t35_ns;
    uint8_t frame[64];
    const size_t flen = encode_read_inputs(1u, frame, sizeof(frame), 0u, 10u);
    uint8_t unit = 0u;
    bh_modbus_pdu_t pdu = {0};

    /* Gap > t1.5 but < t3.5 splits the frame: partial rejected with timing
     * error. The bytes after the gap start a new partial frame. */
    const uint64_t t0 = 1000000ULL;
    const size_t half = flen / 2u;
    assert(bh_modbus_rtu_stream_feed(&s, frame, half, t0) == BH_MODBUS_OK);
    const uint64_t t1 = t0 + t15 + 1u;
    assert(bh_modbus_rtu_stream_feed(&s, frame + half, flen - half, t1) == BH_MODBUS_OK);
    assert(bh_modbus_rtu_stream_next(&s, &unit, &pdu) == BH_MODBUS_ERR_BAD_FRAME);
    assert(s.timing_errors == 1u && s.frames_rejected == 1u);
    assert(bh_modbus_rtu_stream_advance(&s, t1 + t35) == BH_MODBUS_OK);
    assert(bh_modbus_rtu_stream_next(&s, &unit, &pdu) != BH_MODBUS_OK);

    /* Recovery: subsequent valid frame accepted. */
    const uint64_t t2 = t1 + 2u * t35;
    assert(bh_modbus_rtu_stream_feed(&s, frame, flen, t2) == BH_MODBUS_OK);
    assert(bh_modbus_rtu_stream_advance(&s, t2 + t35) == BH_MODBUS_OK);
    assert(bh_modbus_rtu_stream_next(&s, &unit, &pdu) == BH_MODBUS_OK);
    assert(unit == 1u && pdu.fc == BH_MODBUS_FC_READ_INPUT_REGS);
}

static void test_stream_oversized_and_discard_recovery(void) {
    bh_modbus_rtu_stream_t s;
    bh_modbus_rtu_config_t cfg = {115200u, BH_MODBUS_PARITY_NONE, 1u};
    assert(bh_modbus_rtu_stream_init(&s, &cfg) == BH_MODBUS_OK);
    const uint64_t t15 = s.timing.t15_ns;
    const uint64_t t35 = s.timing.t35_ns;
    uint8_t huge[300];
    for (size_t i = 0; i < sizeof(huge); i++) {
        huge[i] = (uint8_t)(i * 7u + 1u);
    }
    uint8_t unit = 0u;
    bh_modbus_pdu_t pdu = {0};

    uint64_t t = 1000000ULL;
    assert(bh_modbus_rtu_stream_feed(&s, huge, 200u, t) == BH_MODBUS_OK);
    t += t15;
    assert(bh_modbus_rtu_stream_feed(&s, huge + 200u, 60u, t) == BH_MODBUS_OK);
    assert(bh_modbus_rtu_stream_next(&s, &unit, &pdu) == BH_MODBUS_ERR_BAD_LENGTH);
    assert(s.oversized_errors == 1u && s.discarding);
    /* While discarding, more bytes within t3.5 are ignored. */
    t += t15;
    assert(bh_modbus_rtu_stream_feed(&s, huge, 10u, t) == BH_MODBUS_OK);
    assert(s.oversized_errors == 1u);
    /* Silence >= t3.5 ends discard mode. */
    t += t35;
    assert(bh_modbus_rtu_stream_advance(&s, t) == BH_MODBUS_OK);
    assert(!s.discarding);

    uint8_t frame[64];
    const size_t flen = encode_read_inputs(1u, frame, sizeof(frame), 0u, 10u);
    t += t15;
    assert(bh_modbus_rtu_stream_feed(&s, frame, flen, t) == BH_MODBUS_OK);
    assert(bh_modbus_rtu_stream_advance(&s, t + t35) == BH_MODBUS_OK);
    assert(bh_modbus_rtu_stream_next(&s, &unit, &pdu) == BH_MODBUS_OK);
    assert(unit == 1u);
}

static void test_stream_clock_edges_and_bounded_queue(void) {
    bh_modbus_rtu_stream_t s;
    bh_modbus_rtu_config_t cfg = {115200u, BH_MODBUS_PARITY_NONE, 1u};
    assert(bh_modbus_rtu_stream_init(&s, &cfg) == BH_MODBUS_OK);
    const uint64_t t35 = s.timing.t35_ns;
    uint8_t frame[64];
    const size_t flen = encode_read_inputs(1u, frame, sizeof(frame), 0u, 10u);
    uint8_t unit = 0u;
    bh_modbus_pdu_t pdu = {0};

    /* Clock regression: no finalize, counted, later forward time finalizes. */
    assert(bh_modbus_rtu_stream_feed(&s, frame, flen, 10000000ULL) == BH_MODBUS_OK);
    assert(bh_modbus_rtu_stream_advance(&s, 5000000ULL) == BH_MODBUS_OK);
    assert(s.clock_errors == 1u);
    assert(bh_modbus_rtu_stream_next(&s, &unit, &pdu) == BH_MODBUS_NEED_MORE);
    assert(bh_modbus_rtu_stream_advance(&s, 10000000ULL + t35) == BH_MODBUS_OK);
    assert(bh_modbus_rtu_stream_next(&s, &unit, &pdu) == BH_MODBUS_OK);

    /* Huge timestamp close to UINT64_MAX: t3.5 silence finalizes without
     * wrapping the elapsed-time arithmetic. */
    assert(bh_modbus_rtu_stream_feed(&s, frame, flen, UINT64_MAX - t35 - 1000u) == BH_MODBUS_OK);
    assert(bh_modbus_rtu_stream_advance(&s, UINT64_MAX) == BH_MODBUS_OK);
    assert(bh_modbus_rtu_stream_next(&s, &unit, &pdu) == BH_MODBUS_OK);

    /* Event queue is bounded: 6 bad frames, 4 events kept, 2 dropped. */
    bh_modbus_rtu_stream_reset(&s);
    for (int i = 0; i < 6; i++) {
        const uint64_t t = (uint64_t)(i + 1) * 10000000ULL;
        const uint8_t junk[3] = {1u, 2u, 3u};
        assert(bh_modbus_rtu_stream_feed(&s, junk, sizeof(junk), t) == BH_MODBUS_OK);
        assert(bh_modbus_rtu_stream_advance(&s, t + t35) == BH_MODBUS_OK);
    }
    assert(s.event_count == BH_MODBUS_RTU_STREAM_EVENT_CAP);
    assert(s.events_dropped == 2u);
    int drained = 0;
    while (bh_modbus_rtu_stream_next(&s, &unit, &pdu) != BH_MODBUS_NEED_MORE) {
        drained++;
    }
    assert(drained == (int)BH_MODBUS_RTU_STREAM_EVENT_CAP);
    assert(s.event_count == 0u);
}

/* ------------------------------------------------------------------------- */
/* Client RTU stream path tests with an injected deterministic transport     */
/* ------------------------------------------------------------------------- */

typedef struct {
    bh_modbus_meter_sim_t sim;
    uint8_t resp[512];
    size_t resp_len;
    size_t resp_pos;
    size_t chunk_size;
    uint64_t byte_delay_ns;
    uint64_t clock_ns;
    bool drop;
    bool bad_crc;
    bool wrong_unit;
    uint32_t sends;
    uint32_t invalidations;
} rtu_loop_t;

static uint64_t rtu_now(void *ctx) {
    return ((rtu_loop_t *)ctx)->clock_ns;
}

static int rtu_send(void *ctx, const uint8_t *buf, size_t len) {
    rtu_loop_t *lb = (rtu_loop_t *)ctx;
    lb->sends++;
    lb->resp_len = 0u;
    lb->resp_pos = 0u;
    lb->clock_ns += 1000ULL; /* short transmit time, well below t1.5 */
    if (lb->drop) {
        return 0;
    }
    uint8_t unit = 0u;
    bh_modbus_pdu_t req = {0};
    assert(bh_modbus_rtu_decode(buf, len, &unit, &req) == BH_MODBUS_OK);
    bh_modbus_pdu_t resp = {0};
    assert(bh_modbus_server_handle_pdu(&lb->sim.map, &req, &resp) == BH_MODBUS_OK);
    const uint8_t out_unit = lb->wrong_unit ? (uint8_t)(unit + 1u) : unit;
    assert(bh_modbus_rtu_encode(out_unit, &resp, lb->resp, sizeof(lb->resp),
                                &lb->resp_len) == BH_MODBUS_OK);
    if (lb->bad_crc) {
        lb->resp[lb->resp_len - 1u] ^= 0x5Au;
    }
    return 0;
}

static int rtu_recv(void *ctx, uint8_t *buf, size_t max_len, size_t *out_len, uint64_t deadline_ns) {
    rtu_loop_t *lb = (rtu_loop_t *)ctx;
    *out_len = 0u;
    if (lb->clock_ns >= deadline_ns) {
        return -1;
    }
    if (lb->resp_pos >= lb->resp_len) {
        /* No more bytes: advance time to the requested deadline (timeout). */
        lb->clock_ns = deadline_ns;
        return -1;
    }
    size_t n = lb->resp_len - lb->resp_pos;
    if (lb->chunk_size > 0u && n > lb->chunk_size) {
        n = lb->chunk_size;
    }
    if (n > max_len) {
        n = max_len;
    }
    memcpy(buf, lb->resp + lb->resp_pos, n);
    lb->resp_pos += n;
    *out_len = n;
    lb->clock_ns += (lb->byte_delay_ns > 0u) ? lb->byte_delay_ns : 1000ULL;
    return 0;
}

static void rtu_invalidate(void *ctx) {
    rtu_loop_t *lb = (rtu_loop_t *)ctx;
    lb->invalidations++;
    lb->resp_len = 0u;
    lb->resp_pos = 0u;
}

static bh_modbus_transport_t rtu_transport(rtu_loop_t *lb) {
    bh_modbus_transport_t tr = {
        .send = rtu_send,
        .recv = rtu_recv,
        .now_ns = rtu_now,
        .ctx = lb,
        .session_invalidate = rtu_invalidate,
    };
    return tr;
}

static void test_client_rtu_stream_exchange_and_recovery(void) {
    rtu_loop_t lb;
    memset(&lb, 0, sizeof(lb));
    bh_modbus_meter_sim_init(&lb.sim, 2310u, 5000u, 4998u, 285);
    lb.clock_ns = 1000000ULL;
    lb.chunk_size = 2u;
    lb.byte_delay_ns = 100000ULL; /* < t1.5 at 115200 */
    bh_modbus_transport_t tr = rtu_transport(&lb);

    bh_modbus_rtu_config_t rtu_cfg = {115200u, BH_MODBUS_PARITY_NONE, 1u};
    bh_modbus_client_t client;
    assert(bh_modbus_client_init_ex(&client, BH_MODBUS_MODE_RTU, &tr, 200000000ULL,
                                    &rtu_cfg) == BH_MODBUS_OK);
    assert(client.rtu_stream_enabled);

    uint16_t regs[10] = {0};
    assert(bh_modbus_client_read_regs(&client, 1u, BH_MODBUS_FC_READ_INPUT_REGS,
                                      0u, 10u, regs) == BH_MODBUS_OK);
    assert(regs[0] == 2310u && regs[1] == 5000u && regs[2] == 1131u);
    assert(regs[3] == 98u && regs[4] == 4998u && regs[5] == 285u);
    assert(regs[8] == 1155u && regs[9] == 0u);
    assert(client.rtu_stream.frames_emitted == 1u);

    /* Invalid CRC -> error, next transaction recovers without latching. */
    lb.bad_crc = true;
    assert(bh_modbus_client_read_regs(&client, 1u, BH_MODBUS_FC_READ_INPUT_REGS,
                                      0u, 10u, regs) == BH_MODBUS_ERR_BAD_CRC);
    lb.bad_crc = false;
    assert(bh_modbus_client_read_regs(&client, 1u, BH_MODBUS_FC_READ_INPUT_REGS,
                                      0u, 10u, regs) == BH_MODBUS_OK);
    assert(regs[0] == 2310u && client.rtu_stream.crc_errors == 1u);

    /* Wrong unit id -> error, then recovery. */
    lb.wrong_unit = true;
    assert(bh_modbus_client_read_regs(&client, 1u, BH_MODBUS_FC_READ_INPUT_REGS,
                                      0u, 10u, regs) == BH_MODBUS_ERR_BAD_UNIT_ID);
    lb.wrong_unit = false;
    assert(bh_modbus_client_read_regs(&client, 1u, BH_MODBUS_FC_READ_INPUT_REGS,
                                      0u, 10u, regs) == BH_MODBUS_OK);

    /* Short response chunked and completed within t1.5: accepted. */
    lb.chunk_size = 6u;
    assert(bh_modbus_client_read_regs(&client, 1u, BH_MODBUS_FC_READ_INPUT_REGS,
                                      0u, 10u, regs) == BH_MODBUS_OK);
    /* Force truncation by capping response after send. */
    lb.chunk_size = 0u;
    lb.drop = true;
    assert(bh_modbus_client_read_regs(&client, 1u, BH_MODBUS_FC_READ_INPUT_REGS,
                                      0u, 10u, regs) == BH_MODBUS_ERR_TIMEOUT);
    lb.drop = false;
    assert(bh_modbus_client_read_regs(&client, 1u, BH_MODBUS_FC_READ_INPUT_REGS,
                                      0u, 10u, regs) == BH_MODBUS_OK);

    /* Complete response delivered after a dropped one recovers cleanly. */
    lb.bad_crc = false;
    const uint64_t before = client.rtu_stream.frames_emitted;
    assert(bh_modbus_client_read_regs(&client, 1u, BH_MODBUS_FC_READ_INPUT_REGS,
                                      0u, 10u, regs) == BH_MODBUS_OK);
    assert(client.rtu_stream.frames_emitted == before + 1u);

    /* Invalid RTU config is rejected; TCP ignores the RTU config. */
    bh_modbus_rtu_config_t bad_cfg = {0u, BH_MODBUS_PARITY_NONE, 1u};
    bh_modbus_client_t bad;
    assert(bh_modbus_client_init_ex(&bad, BH_MODBUS_MODE_RTU, &tr, 1000000ULL,
                                    &bad_cfg) == BH_MODBUS_ERR_INVALID_ARG);
    bh_modbus_rtu_config_t bogus = {1u, BH_MODBUS_PARITY_NONE, 1u};
    bh_modbus_client_t tcp;
    assert(bh_modbus_client_init_ex(&tcp, BH_MODBUS_MODE_TCP, &tr, 1000000ULL,
                                    &bogus) == BH_MODBUS_OK);
    assert(!tcp.rtu_stream_enabled);
}

static void test_energy_monitor_rtu_transport(void) {
    rtu_loop_t lb;
    memset(&lb, 0, sizeof(lb));
    bh_modbus_meter_sim_init(&lb.sim, 2310u, 5000u, 4998u, 285);
    lb.clock_ns = 5000000ULL;
    lb.chunk_size = 3u;
    lb.byte_delay_ns = 100000ULL;
    bh_modbus_transport_t tr = rtu_transport(&lb);

    bh_energy_monitor_config_t cfg = {
        .unit_id = 1u,
        .poll_interval_ns = 100000000ULL,
        .stale_timeout_ns = 0u,
        .timeout_ns = 200000000ULL,
    };
    bh_modbus_rtu_config_t rtu_cfg = {115200u, BH_MODBUS_PARITY_NONE, 1u};
    bh_energy_monitor_t mon;
    assert(bh_energy_monitor_init_ex(&mon, &cfg, BH_ENERGY_TRANSPORT_RTU, NULL, &tr)
           == BH_MODBUS_ERR_INVALID_ARG);
    bh_modbus_rtu_config_t bad_cfg = {0u, BH_MODBUS_PARITY_NONE, 1u};
    assert(bh_energy_monitor_init_ex(&mon, &cfg, BH_ENERGY_TRANSPORT_RTU, &bad_cfg, &tr)
           != BH_MODBUS_OK);
    assert(bh_energy_monitor_init_ex(&mon, &cfg, (bh_energy_transport_t)7, &rtu_cfg, &tr)
           == BH_MODBUS_ERR_INVALID_ARG);
    assert(bh_energy_monitor_init_ex(&mon, &cfg, BH_ENERGY_TRANSPORT_RTU, &rtu_cfg, &tr)
           == BH_MODBUS_OK);
    assert(mon.transport == BH_ENERGY_TRANSPORT_RTU);
    assert(mon.client.mode == BH_MODBUS_MODE_RTU && mon.client.rtu_stream_enabled);

    bh_energy_sample_t sample = {0};
    assert(bh_energy_monitor_poll(&mon, &sample) == BH_MODBUS_OK);
    assert(sample.valid && !sample.stale && sample.sequence == 1u);
    assert(sample.voltage_dv == 2310u && sample.current_ma == 5000u);
    assert(sample.active_power_w == 1131u && sample.apparent_power_va == 1155u);
    assert(sample.power_factor_centi == 98u && sample.frequency_chz == 4998u);
    assert(sample.temperature_dc == 285);
}

int main(void) {
    test_timing_rules();
    test_stream_valid_partial_back_to_back();
    test_stream_crc_unit_truncated_noise();
    test_stream_invalid_interchar_timing();
    test_stream_oversized_and_discard_recovery();
    test_stream_clock_edges_and_bounded_queue();
    test_client_rtu_stream_exchange_and_recovery();
    test_energy_monitor_rtu_transport();
    printf("PASS: test_modbus_rtu (timing, partial/back-to-back, CRC, unit, truncated, oversized, inter-char, timeout, recovery, clock, RTU monitor)\n");
    return 0;
}
