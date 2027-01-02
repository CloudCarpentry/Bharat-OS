#include "services/time_sync/ntp_sim.h"
#include <limits.h>

#define SIM_NS_PER_SEC 1000000000ULL

static uint32_t rng_next(bh_ntp_simnet_t *sim) {
    uint32_t x = sim->rng_state;
    if (x == 0u) {
        x = 0x6d2b79f5u;
    }
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    sim->rng_state = x;
    return x;
}

static uint64_t raw_delta_from_ns(uint64_t ns) {
    uint64_t sec = ns / SIM_NS_PER_SEC;
    uint64_t nsec = ns % SIM_NS_PER_SEC;
    return (sec << 32) | ((nsec << 32) / SIM_NS_PER_SEC);
}

static uint64_t add_signed_ns(uint64_t raw, int64_t delta_ns) {
    bool neg = delta_ns < 0;
    uint64_t mag;
    bh_ntp_abs_i64(delta_ns, &mag);
    uint64_t d = raw_delta_from_ns(mag);
    return neg ? (raw - d) : (raw + d);
}

static uint64_t scale_ppb_to_ns_signed(int64_t ppb, uint64_t elapsed_ns) {
    uint64_t mag;
    bh_ntp_abs_i64(ppb, &mag);
    uint64_t sec = elapsed_ns / SIM_NS_PER_SEC;
    uint64_t nsec = elapsed_ns % SIM_NS_PER_SEC;
    if (mag != 0u && sec > UINT64_MAX / mag) {
        return UINT64_MAX / 2u;
    }
    uint64_t whole = sec * mag;
    if (whole > UINT64_MAX - nsec) {
        return UINT64_MAX / 2u;
    }
    uint64_t frac = (nsec * (mag % SIM_NS_PER_SEC)) / SIM_NS_PER_SEC +
                    (mag / SIM_NS_PER_SEC) * nsec;
    if (whole > UINT64_MAX - frac) {
        return UINT64_MAX / 2u;
    }
    return whole + frac;
}

static uint64_t server_clock_ntp(const bh_ntp_simnet_t *sim,
                                 const bh_ntp_sim_server_t *srv,
                                 uint64_t now_ns) {
    uint64_t raw = sim->base_ntp_raw + raw_delta_from_ns(now_ns);
    int64_t drift_ns = 0;
    uint64_t drift_mag = scale_ppb_to_ns_signed(srv->cfg.drift_ppb, now_ns);
    if (srv->cfg.drift_ppb < 0) {
        if (drift_mag > (uint64_t)INT64_MAX) {
            drift_mag = (uint64_t)INT64_MAX;
        }
        drift_ns = -(int64_t)drift_mag;
    } else {
        if (drift_mag > (uint64_t)INT64_MAX) {
            drift_mag = (uint64_t)INT64_MAX;
        }
        drift_ns = (int64_t)drift_mag;
    }
    raw = add_signed_ns(raw, srv->cfg.clock_offset_ns);
    raw = add_signed_ns(raw, drift_ns);
    if (srv->cfg.clock_step_ns != 0 &&
        now_ns >= srv->cfg.clock_step_at_ns) {
        raw = add_signed_ns(raw, srv->cfg.clock_step_ns);
    }
    return raw;
}

static void put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void put_be64(uint8_t *p, uint64_t v) {
    put_be32(p, (uint32_t)(v >> 32));
    put_be32(p + 4, (uint32_t)v);
}

static uint32_t read_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint64_t read_be64(const uint8_t *p) {
    return ((uint64_t)read_be32(p) << 32) | (uint64_t)read_be32(p + 4);
}

static bool enqueue(bh_ntp_simnet_t *sim, uint64_t due_ns, uint32_t address,
                    uint16_t port, const uint8_t data[BH_NTP_PACKET_SIZE]) {
    if (sim->queue_len >= BH_NTP_SIM_QUEUE) {
        return false;
    }
    bh_ntp_sim_packet_t *p = &sim->queue[sim->queue_len++];
    p->due_ns = due_ns;
    p->order = sim->next_order++;
    p->address = address;
    p->port = port;
    p->len = BH_NTP_PACKET_SIZE;
    for (uint32_t i = 0u; i < BH_NTP_PACKET_SIZE; i++) {
        p->data[i] = data[i];
    }
    return true;
}

static void build_response(uint8_t out[BH_NTP_PACKET_SIZE], uint8_t stratum,
                           uint32_t refid, uint8_t poll, uint64_t ref_ts,
                           uint64_t orig_ts, uint64_t recv_ts, uint64_t xmit_ts) {
    for (uint32_t i = 0u; i < BH_NTP_PACKET_SIZE; i++) {
        out[i] = 0u;
    }
    out[0] = (uint8_t)((BH_NTP_VERSION << 3) | BH_NTP_MODE_SERVER);
    out[1] = stratum;
    out[2] = poll;
    out[3] = (uint8_t)(int8_t)-20;
    put_be32(out + 4, 0u);         /* root delay */
    put_be32(out + 8, 0x00000040u);/* root dispersion ~0.98 ms */
    put_be32(out + 12, refid);
    put_be64(out + 16, ref_ts);
    put_be64(out + 24, orig_ts);
    put_be64(out + 32, recv_ts);
    put_be64(out + 40, xmit_ts);
}

static int sim_send(void *ctx, uint64_t now_ns, uint32_t address, uint16_t port,
                    const uint8_t *data, size_t len) {
    bh_ntp_simnet_t *sim = (bh_ntp_simnet_t *)ctx;
    if (!sim || !data || len != BH_NTP_PACKET_SIZE) {
        return -1;
    }
    sim->sent_by_client++;
    int match = -1;
    for (uint32_t i = 0u; i < sim->server_count; i++) {
        if (sim->servers[i].cfg.address == address &&
            sim->servers[i].cfg.port == port) {
            match = (int)i;
            break;
        }
    }
    if (match < 0) {
        return 0; /* no server at destination: drop */
    }
    bh_ntp_sim_server_t *srv = &sim->servers[match];
    srv->requests++;
    if (!srv->cfg.available) {
        srv->dropped_unavailable++;
        return 0;
    }

    uint64_t orig = read_be64(data + 40);
    uint8_t poll = data[2];
    uint64_t server_now = server_clock_ntp(sim, srv, now_ns);

    if (srv->cfg.rate_limit_ns > 0u && srv->has_last_request &&
        now_ns > srv->last_request_ns &&
        (now_ns - srv->last_request_ns) < srv->cfg.rate_limit_ns) {
        srv->rate_limited++;
        uint8_t kod[BH_NTP_PACKET_SIZE];
        uint64_t ref = server_now > (1ULL << 32) ? server_now - (1ULL << 32) : server_now;
        uint32_t code = srv->cfg.rate_limit_code;
        if (code == 0u) {
            code = 0x52415445u; /* RATE */
        }
        build_response(kod, 0u, code, poll, ref, orig, server_now, server_now);
        uint64_t up = srv->cfg.latency_ns + srv->cfg.asymmetric_up_ns;
        uint64_t down = srv->cfg.latency_ns + srv->cfg.asymmetric_down_ns;
        (void)enqueue(sim, now_ns + up + down, address, port, kod);
        srv->replies++;
        return 0;
    }
    srv->last_request_ns = now_ns;
    srv->has_last_request = true;

    if (srv->cfg.loss_percent > 0u &&
        (rng_next(sim) % 100u) < srv->cfg.loss_percent) {
        srv->dropped_loss++;
        return 0;
    }

    uint64_t jitter_up = 0u;
    uint64_t jitter_down = 0u;
    if (srv->cfg.latency_jitter_ns > 0u) {
        jitter_up = rng_next(sim) % (srv->cfg.latency_jitter_ns + 1u);
        jitter_down = rng_next(sim) % (srv->cfg.latency_jitter_ns + 1u);
    }
    uint64_t up = srv->cfg.latency_ns + srv->cfg.asymmetric_up_ns + jitter_up;
    uint64_t down = srv->cfg.latency_ns + srv->cfg.asymmetric_down_ns + jitter_down;
    if (up > UINT64_MAX - now_ns) {
        return 0;
    }
    uint64_t arrival = now_ns + up;
    uint64_t recv_ts = server_clock_ntp(sim, srv, arrival);
    uint64_t xmit_ts = recv_ts;
    uint64_t ref_ts = recv_ts > (1ULL << 32) ? recv_ts - (1ULL << 32) : recv_ts;

    uint8_t resp[BH_NTP_PACKET_SIZE];
    uint8_t stratum = srv->cfg.stratum;
    build_response(resp, stratum ? stratum : 1u, 0x47505300u /* GPS */, poll,
                   ref_ts, orig, recv_ts, xmit_ts);

    uint64_t due = arrival + down;
    if (enqueue(sim, due, address, port, resp)) {
        srv->replies++;
    }

    if (srv->cfg.duplicate_percent > 0u &&
        (rng_next(sim) % 100u) < srv->cfg.duplicate_percent) {
        uint64_t dup_delay = srv->cfg.duplicate_delay_ns;
        if (dup_delay == 0u) {
            dup_delay = 1000000ULL;
        }
        (void)enqueue(sim, due + dup_delay, address, port, resp);
        srv->replies++;
    }
    return 0;
}

static int sim_recv(void *ctx, uint64_t now_ns, uint32_t *address, uint16_t *port,
                    uint8_t *buf, size_t cap, size_t *len_out) {
    bh_ntp_simnet_t *sim = (bh_ntp_simnet_t *)ctx;
    if (!sim || !address || !port || !buf || !len_out) {
        return -1;
    }
    int best = -1;
    for (uint32_t i = 0u; i < sim->queue_len; i++) {
        const bh_ntp_sim_packet_t *p = &sim->queue[i];
        if (p->due_ns > now_ns) {
            continue;
        }
        if (best < 0 || p->due_ns < sim->queue[best].due_ns ||
            (p->due_ns == sim->queue[best].due_ns &&
             p->order < sim->queue[best].order)) {
            best = (int)i;
        }
    }
    if (best < 0) {
        return 0;
    }
    bh_ntp_sim_packet_t pkt = sim->queue[best];
    for (uint32_t i = (uint32_t)best + 1u; i < sim->queue_len; i++) {
        sim->queue[i - 1u] = sim->queue[i];
    }
    sim->queue_len--;
    if (cap < pkt.len) {
        return -1;
    }
    for (uint32_t i = 0u; i < pkt.len; i++) {
        buf[i] = pkt.data[i];
    }
    *len_out = pkt.len;
    *address = pkt.address;
    *port = pkt.port;
    sim->delivered++;
    return 1;
}

void bh_ntp_simnet_init(bh_ntp_simnet_t *sim, uint32_t seed,
                        int64_t base_unix_seconds, uint32_t base_unix_nanoseconds) {
    if (!sim) {
        return;
    }
    for (uint32_t i = 0u; i < sizeof(*sim); i++) {
        ((uint8_t *)sim)[i] = 0u;
    }
    sim->rng_state = seed ? seed : 1u;
    bh_ntp_civil_t base;
    base.seconds = base_unix_seconds;
    base.nanoseconds = base_unix_nanoseconds;
    uint64_t raw = 0u;
    if (bh_ntp_from_civil(&base, 0u, &raw)) {
        sim->base_ntp_raw = raw;
    }
}

int bh_ntp_simnet_add_server(bh_ntp_simnet_t *sim,
                             const bh_ntp_sim_server_config_t *cfg) {
    if (!sim || !cfg || sim->server_count >= BH_NTP_SIM_MAX_SERVERS) {
        return -1;
    }
    uint32_t idx = sim->server_count++;
    sim->servers[idx].cfg = *cfg;
    if (sim->servers[idx].cfg.stratum == 0u) {
        sim->servers[idx].cfg.stratum = 1u;
    }
    return (int)idx;
}

bh_ntp_transport_t bh_ntp_simnet_transport(bh_ntp_simnet_t *sim) {
    bh_ntp_transport_t t;
    t.ctx = sim;
    t.send = sim_send;
    t.recv = sim_recv;
    return t;
}
