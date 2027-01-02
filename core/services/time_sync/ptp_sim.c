#include "services/time_sync/ptp_sim.h"
#include "services/time_sync/ptp_packet.h"
#include <string.h>

static uint32_t rng_next(bh_ptp_simnet_t *s) {
    s->seed = s->seed * UINT32_C(1664525) + UINT32_C(1013904223);
    return s->seed;
}

static void put16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v;
}
static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}
static void put48(uint8_t *p, uint64_t v) {
    p[0] = (uint8_t)(v >> 40); p[1] = (uint8_t)(v >> 32);
    p[2] = (uint8_t)(v >> 24); p[3] = (uint8_t)(v >> 16);
    p[4] = (uint8_t)(v >> 8); p[5] = (uint8_t)v;
}
static void put64(uint8_t *p, int64_t v) {
    uint64_t u = (uint64_t)v;
    for (int i = 7; i >= 0; --i) { p[i] = (uint8_t)u; u >>= 8; }
}

static uint64_t ns_to_ptp_sec(uint64_t ns) {
    return ns / UINT64_C(1000000000);
}
static uint32_t ns_to_ptp_nsec(uint64_t ns) {
    return (uint32_t)(ns % UINT64_C(1000000000));
}

static uint64_t apply_drift(uint64_t base_ns, uint64_t elapsed_ns,
                            int64_t drift_ppb) {
    if (drift_ppb == 0) return base_ns + elapsed_ns;
    uint64_t whole_seconds = elapsed_ns / UINT64_C(1000000000);
    uint64_t remainder = elapsed_ns % UINT64_C(1000000000);
    uint64_t mag = drift_ppb < 0
                       ? (uint64_t)(-(drift_ppb + 1)) + 1u
                       : (uint64_t)drift_ppb;
    uint64_t whole;
    uint64_t rem;
    if (whole_seconds > UINT64_MAX / mag) whole = UINT64_MAX;
    else whole = whole_seconds * mag;
    if (remainder > UINT64_MAX / mag) rem = UINT64_MAX;
    else rem = remainder * mag / UINT64_C(1000000000);
    uint64_t delta;
    if (whole > UINT64_MAX - rem) delta = UINT64_MAX;
    else delta = whole + rem;
    uint64_t adjusted;
    if (base_ns > UINT64_MAX - elapsed_ns) adjusted = UINT64_MAX;
    else adjusted = base_ns + elapsed_ns;
    if (drift_ppb < 0) {
        if (adjusted >= delta) return adjusted - delta;
        return 0u;
    }
    if (adjusted > UINT64_MAX - delta) return UINT64_MAX;
    return adjusted + delta;
}

static void build_header(uint8_t *p, uint8_t type, uint8_t domain,
                         uint16_t len, uint16_t seq,
                         const bh_ptp_port_identity_t *source,
                         int64_t correction) {
    memset(p, 0, len);
    p[0] = type;
    p[1] = BH_PTP_VERSION_2;
    put16(p + 2, len);
    p[4] = domain;
    put64(p + 8, correction);
    memcpy(p + 20, source->clock_identity, 8);
    put16(p + 28, source->port_identity);
    put16(p + 30, seq);
}

static void enqueue(bh_ptp_simnet_t *s, uint64_t due, uint64_t capture,
                    const uint8_t *bytes, uint16_t len) {
    if (rng_next(s) % 100u < s->loss_percent) return;
    for (uint32_t i = 0u; i < BH_PTP_SIM_QUEUE; ++i) {
        if (!s->queue[i].used) {
            s->queue[i].used = true;
            s->queue[i].due_ns = due;
            s->queue[i].capture_ns = capture;
            s->queue[i].len = len;
            memcpy(s->queue[i].bytes, bytes, len);
            if (s->duplicate_packets) {
                for (uint32_t j = i + 1u; j < BH_PTP_SIM_QUEUE; ++j) {
                    if (!s->queue[j].used) {
                        s->queue[j] = s->queue[i];
                        s->queue[j].due_ns += 1u;
                        break;
                    }
                }
            }
            break;
        }
    }
}

void bh_ptp_simnet_init(bh_ptp_simnet_t *s, uint32_t seed,
                        uint64_t start_ns, uint64_t interval_ns) {
    if (!s) return;
    memset(s, 0, sizeof(*s));
    s->seed = seed ? seed : 1u;
    s->now_ns = start_ns;
    s->base_ns = start_ns;
    s->interval_ns = interval_ns ? interval_ns : UINT64_C(100000000);
    s->symmetric_delay_ns = UINT64_C(100000);
    s->reference_port.port_identity = 1u;
    s->client_port.port_identity = 1u;
    for (uint32_t i = 0u; i < 8u; ++i) {
        s->reference_port.clock_identity[i] = (uint8_t)(0x70u + i);
        s->client_port.clock_identity[i] = (uint8_t)(0x80u + i);
    }
}

void bh_ptp_simnet_reset_reference(bh_ptp_simnet_t *s) {
    if (s) s->reference_failed = false;
}
void bh_ptp_simnet_fail_reference(bh_ptp_simnet_t *s) {
    if (s) s->reference_failed = true;
}
void bh_ptp_simnet_jump_client(bh_ptp_simnet_t *s, int64_t jump_ns) {
    if (s) s->clock_jump_ns += jump_ns;
}

void bh_ptp_simnet_tick(bh_ptp_simnet_t *s, bh_ptp_engine_t *engine,
                        uint64_t now_ns) {
    if (!s || !engine) return;
    s->now_ns = now_ns;
    uint64_t elapsed = now_ns >= s->base_ns ? now_ns - s->base_ns : 0u;
    uint64_t ref_ns = apply_drift(s->base_ns, elapsed,
                                  s->reference_drift_ppb);
    uint64_t client_ns = apply_drift(s->base_ns, elapsed,
                                     s->client_drift_ppb);
    if (s->clock_jump_ns >= 0) client_ns += (uint64_t)s->clock_jump_ns;
    else if (client_ns >= (uint64_t)(-s->clock_jump_ns))
        client_ns -= (uint64_t)(-s->clock_jump_ns);

    if (!s->reference_failed) {
        ++s->sequence_id;
        uint16_t seq = s->sequence_id;
        uint8_t sync[BH_PTP_SYNC_SIZE];
        build_header(sync, BH_PTP_MSG_SYNC, engine->cfg.domain,
                     BH_PTP_SYNC_SIZE, seq, &s->reference_port, 0);
        uint64_t sync_master_ns = ref_ns;
        put48(sync + 34, ns_to_ptp_sec(sync_master_ns));
        put32(sync + 40, ns_to_ptp_nsec(sync_master_ns));
        uint64_t sync_receive = client_ns + s->symmetric_delay_ns +
                                s->forward_extra_ns;

        uint8_t follow[BH_PTP_FOLLOW_UP_SIZE];
        build_header(follow, BH_PTP_MSG_FOLLOW_UP, engine->cfg.domain,
                     BH_PTP_FOLLOW_UP_SIZE, seq, &s->reference_port, 0);
        put48(follow + 34, ns_to_ptp_sec(sync_master_ns));
        put32(follow + 40, ns_to_ptp_nsec(sync_master_ns));

        if (s->follow_before_sync) {
            enqueue(s, now_ns + s->symmetric_delay_ns, sync_receive,
                    follow, BH_PTP_FOLLOW_UP_SIZE);
            enqueue(s, now_ns + s->symmetric_delay_ns, sync_receive,
                    sync, BH_PTP_SYNC_SIZE);
        } else {
            enqueue(s, now_ns + s->symmetric_delay_ns, sync_receive,
                    sync, BH_PTP_SYNC_SIZE);
            enqueue(s, now_ns + s->symmetric_delay_ns, sync_receive,
                    follow, BH_PTP_FOLLOW_UP_SIZE);
        }

        uint8_t req[BH_PTP_DELAY_REQ_SIZE];
        bh_ptp_timestamp_t req_origin = {
            ns_to_ptp_sec(client_ns), ns_to_ptp_nsec(client_ns)
        };
        bh_ptp_build_delay_req(engine->cfg.domain, &s->client_port,
                               seq, &req_origin, 0, req);
        uint64_t req_transmit = client_ns;
        uint64_t master_receive = ref_ns + s->symmetric_delay_ns +
                                  s->reverse_extra_ns;
        enqueue(s, now_ns + s->symmetric_delay_ns, req_transmit,
                req, BH_PTP_DELAY_REQ_SIZE);

        uint8_t resp[BH_PTP_DELAY_RESP_SIZE];
        build_header(resp, BH_PTP_MSG_DELAY_RESP, engine->cfg.domain,
                     BH_PTP_DELAY_RESP_SIZE, seq, &s->reference_port, 0);
        put48(resp + 34, ns_to_ptp_sec(master_receive));
        put32(resp + 40, ns_to_ptp_nsec(master_receive));
        memcpy(resp + 44, s->client_port.clock_identity, 8);
        put16(resp + 52, s->client_port.port_identity);
        enqueue(s, now_ns + (s->symmetric_delay_ns * 2u) +
                    s->reverse_extra_ns, master_receive, resp,
                BH_PTP_DELAY_RESP_SIZE);
    }

    while (true) {
        int64_t best = -1;
        for (uint32_t i = 0u; i < BH_PTP_SIM_QUEUE; ++i) {
            if (s->queue[i].used && s->queue[i].due_ns <= now_ns &&
                (best < 0 || s->queue[i].due_ns < s->queue[best].due_ns))
                best = (int64_t)i;
        }
        if (best < 0) break;
        bh_ptp_sim_packet_t pkt = s->queue[best];
        s->queue[best].used = false;
        bh_ptp_engine_feed(engine, pkt.capture_ns, pkt.bytes, pkt.len);
    }
}
