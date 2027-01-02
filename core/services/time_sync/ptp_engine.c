#include "services/time_sync/ptp_engine.h"
#include <limits.h>
#include <string.h>

static bool port_equal(const bh_ptp_port_identity_t *a,
                       const bh_ptp_port_identity_t *b) {
    return a->port_identity == b->port_identity &&
           memcmp(a->clock_identity, b->clock_identity, 8) == 0;
}

bh_ptp_engine_config_t bh_ptp_engine_default_config(void) {
    bh_ptp_engine_config_t c;
    memset(&c, 0, sizeof(c));
    c.domain = 0u;
    c.source_stale_ns = UINT64_C(5000000000);
    c.max_holdover_ns = UINT64_C(300000000000);
    c.max_path_delay_ns = UINT64_C(1000000000);
    c.max_abs_offset_ns = UINT64_C(600000000000);
    c.max_uncertainty_ns = UINT64_C(1000000000);
    c.holdover_drift_ppb = 1000;
    return c;
}

bool bh_ptp_engine_init(bh_ptp_engine_t *engine,
                        const bh_ptp_engine_config_t *cfg) {
    if (!engine || !cfg || cfg->source_stale_ns == 0u ||
        cfg->max_holdover_ns == 0u)
        return false;
    memset(engine, 0, sizeof(*engine));
    engine->cfg = *cfg;
    return true;
}

static bh_ptp_sync_pending_t *find_sync(bh_ptp_engine_t *e, uint16_t seq,
                                        const bh_ptp_port_identity_t *source) {
    for (uint32_t i = 0u; i < BH_PTP_MAX_SYNC_PENDING; ++i) {
        bh_ptp_sync_pending_t *p = &e->sync_pending[i];
        if (p->used && p->sequence_id == seq && port_equal(&p->source, source))
            return p;
    }
    return NULL;
}

static bh_ptp_sync_pending_t *allocate_sync(bh_ptp_engine_t *e) {
    for (uint32_t i = 0u; i < BH_PTP_MAX_SYNC_PENDING; ++i) {
        if (!e->sync_pending[i].used) {
            memset(&e->sync_pending[i], 0, sizeof(e->sync_pending[i]));
            return &e->sync_pending[i];
        }
    }
    memmove(&e->sync_pending[0], &e->sync_pending[1],
            (BH_PTP_MAX_SYNC_PENDING - 1u) * sizeof(e->sync_pending[0]));
    memset(&e->sync_pending[BH_PTP_MAX_SYNC_PENDING - 1u], 0,
           sizeof(e->sync_pending[0]));
    return &e->sync_pending[BH_PTP_MAX_SYNC_PENDING - 1u];
}

static bh_ptp_delay_pending_t *find_delay(bh_ptp_engine_t *e, uint16_t seq,
                                          const bh_ptp_port_identity_t *source) {
    for (uint32_t i = 0u; i < BH_PTP_MAX_DELAY_PENDING; ++i) {
        bh_ptp_delay_pending_t *p = &e->delay_pending[i];
        if (p->used && p->sequence_id == seq && port_equal(&p->source, source))
            return p;
    }
    return NULL;
}

static bh_ptp_delay_pending_t *allocate_delay(bh_ptp_engine_t *e) {
    for (uint32_t i = 0u; i < BH_PTP_MAX_DELAY_PENDING; ++i) {
        if (!e->delay_pending[i].used) {
            memset(&e->delay_pending[i], 0, sizeof(e->delay_pending[i]));
            return &e->delay_pending[i];
        }
    }
    memmove(&e->delay_pending[0], &e->delay_pending[1],
            (BH_PTP_MAX_DELAY_PENDING - 1u) * sizeof(e->delay_pending[0]));
    memset(&e->delay_pending[BH_PTP_MAX_DELAY_PENDING - 1u], 0,
           sizeof(e->delay_pending[0]));
    return &e->delay_pending[BH_PTP_MAX_DELAY_PENDING - 1u];
}

static void push_sample(bh_ptp_engine_t *e, const bh_ptp_sample_t *s) {
    e->history[e->history_head] = *s;
    e->history_head = (e->history_head + 1u) % BH_PTP_MAX_SAMPLES;
    if (e->history_count < BH_PTP_MAX_SAMPLES) ++e->history_count;
    e->filtered_offset_ns = s->offset_ns;
    e->filtered_uncertainty_ns = s->uncertainty_ns;
    e->last_accept_ns = s->monotonic_ns;
    e->ever_accepted = true;
    ++e->accepted_samples;

    if (e->history_count >= 2u) {
        uint32_t newest_idx = (e->history_head + BH_PTP_MAX_SAMPLES - 1u)
                              % BH_PTP_MAX_SAMPLES;
        uint32_t previous_idx = (e->history_head + BH_PTP_MAX_SAMPLES - 2u)
                                % BH_PTP_MAX_SAMPLES;
        bh_ptp_sample_t *newest = &e->history[newest_idx];
        bh_ptp_sample_t *previous = &e->history[previous_idx];
        if (newest->monotonic_ns > previous->monotonic_ns) {
            int64_t delta_t = (int64_t)(newest->monotonic_ns -
                                        previous->monotonic_ns);
            int64_t delta_o = newest->offset_ns - previous->offset_ns;
            if (delta_t > 0) {
                uint64_t mag_o = delta_o < 0
                                   ? (uint64_t)(-(delta_o + 1)) + 1u
                                   : (uint64_t)delta_o;
                uint64_t q = mag_o / (uint64_t)delta_t;
                uint64_t r = mag_o % (uint64_t)delta_t;
                uint64_t ppb;
                if (q >= UINT64_C(9223372036854775)) ppb = (uint64_t)INT64_MAX;
                else {
                    ppb = q * UINT64_C(1000000000);
                    uint64_t rem_ppb;
                    if (r > UINT64_MAX / UINT64_C(1000000000))
                        rem_ppb = UINT64_C(1000000000);
                    else
                        rem_ppb = r * UINT64_C(1000000000) /
                                  (uint64_t)delta_t;
                    if (rem_ppb > UINT64_MAX - ppb) ppb = (uint64_t)INT64_MAX;
                    else ppb += rem_ppb;
                    if (ppb > (uint64_t)INT64_MAX) ppb = (uint64_t)INT64_MAX;
                }
                e->estimated_drift_ppb = delta_o < 0
                                           ? -(int64_t)ppb
                                           : (int64_t)ppb;
            }
        }
    }
}

static void try_complete(bh_ptp_engine_t *e, bh_ptp_sync_pending_t *sync,
                         bh_ptp_delay_pending_t *delay, uint64_t now_ns) {
    if (!sync->follow_seen || !delay->used) return;
    int64_t t1, t2, t3, t4;
    if (!bh_ptp_ts_to_ns(sync->follow_timestamp.seconds,
                         sync->follow_timestamp.nanoseconds, &t1))
        return;
    t2 = (int64_t)sync->sync_local_ns;
    t3 = (int64_t)delay->transmit_local_ns;
    t4 = (int64_t)sync->received_ns;

    bh_ptp_offset_delay_t od;
    bh_ptp_arith_status_t st = bh_ptp_compute_offset_delay(
        t1, t2, t3, t4, sync->follow_correction_ns,
        delay->correction_ns, &od);
    if (st != BH_PTP_ARITH_OK) {
        ++e->rejected_implausible;
        sync->used = false;
        delay->used = false;
        return;
    }
    if (od.path_delay_ns < 0 ||
        (uint64_t)od.path_delay_ns > e->cfg.max_path_delay_ns ||
        od.offset_ns < (int64_t)-e->cfg.max_abs_offset_ns ||
        od.offset_ns > (int64_t)e->cfg.max_abs_offset_ns) {
        ++e->rejected_implausible;
        sync->used = false;
        delay->used = false;
        return;
    }
    bh_ptp_sample_t s;
    memset(&s, 0, sizeof(s));
    s.offset_ns = od.offset_ns;
    s.path_delay_ns = od.path_delay_ns;
    s.uncertainty_ns = od.uncertainty_ns +
                       (uint64_t)(od.path_delay_ns > 0 ? od.path_delay_ns / 4 : 0);
    if (s.uncertainty_ns > e->cfg.max_uncertainty_ns)
        s.uncertainty_ns = e->cfg.max_uncertainty_ns;
    s.monotonic_ns = now_ns;
    s.sync_sequence = sync->sequence_id;
    s.delay_sequence = delay->sequence_id;
    push_sample(e, &s);
    sync->used = false;
    delay->used = false;
}

void bh_ptp_engine_feed(bh_ptp_engine_t *e, uint64_t capture_monotonic_ns,
                        const uint8_t *buf, size_t len) {
    if (!e || !buf) return;
    bh_ptp_packet_t pkt;
    bh_ptp_status_t st = bh_ptp_parse_packet(buf, len, e->cfg.domain, &pkt);
    if (st != BH_PTP_PARSE_OK) {
        ++e->rejected_malformed;
        if (st == BH_PTP_ERR_TYPE || st == BH_PTP_ERR_PROFILE)
            ++e->rejected_unsupported;
        return;
    }
    int64_t correction;
    if (!bh_ptp_correction_to_ns(pkt.correction_raw, &correction)) {
        ++e->rejected_malformed;
        return;
    }

    if (pkt.type == BH_PTP_MSG_SYNC) {
        bh_ptp_sync_pending_t *p = find_sync(e, pkt.sequence_id, &pkt.source);
        if (p) {
            if (p->sync_seen) { ++e->rejected_duplicate; return; }
            p->sync_seen = true;
            p->sync_timestamp = pkt.origin_timestamp;
            p->sync_correction_ns = correction;
            p->sync_local_ns = capture_monotonic_ns;
            p->received_ns = capture_monotonic_ns;
            return;
        }
        p = allocate_sync(e);
        p->used = p->sync_seen = true;
        p->sequence_id = pkt.sequence_id;
        p->source = pkt.source;
        p->sync_timestamp = pkt.origin_timestamp;
        p->sync_correction_ns = correction;
        p->sync_local_ns = capture_monotonic_ns;
        p->received_ns = capture_monotonic_ns;
    } else if (pkt.type == BH_PTP_MSG_FOLLOW_UP) {
        bh_ptp_sync_pending_t *p = find_sync(e, pkt.sequence_id, &pkt.source);
        if (!p) {
            p = allocate_sync(e);
            p->used = p->follow_seen = true;
            p->sequence_id = pkt.sequence_id;
            p->source = pkt.source;
            p->follow_timestamp = pkt.precise_origin_timestamp;
            p->follow_correction_ns = correction;
            ++e->rejected_out_of_order;
            return;
        }
        if (p->follow_seen) { ++e->rejected_duplicate; return; }
        p->follow_seen = true;
        p->follow_timestamp = pkt.precise_origin_timestamp;
        p->follow_correction_ns = correction;
    } else if (pkt.type == BH_PTP_MSG_DELAY_REQ) {
        bh_ptp_delay_pending_t *p = find_delay(e, pkt.sequence_id, &pkt.source);
        if (p) { ++e->rejected_duplicate; return; }
        p = allocate_delay(e);
        p->used = true;
        p->sequence_id = pkt.sequence_id;
        p->source = pkt.source;
        p->transmit_local_ns = capture_monotonic_ns;
        p->correction_ns = correction;
    } else if (pkt.type == BH_PTP_MSG_DELAY_RESP) {
        bh_ptp_delay_pending_t *d = find_delay(e, pkt.sequence_id,
                                               &pkt.requesting_port);
        if (!d) { ++e->rejected_out_of_order; return; }
        d->correction_ns += correction;
        int64_t master_rx;
        if (!bh_ptp_ts_to_ns(pkt.receive_timestamp.seconds,
                             pkt.receive_timestamp.nanoseconds, &master_rx)) {
            ++e->rejected_implausible;
            return;
        }
        bh_ptp_sync_pending_t *s = NULL;
        for (uint32_t i = 0u; i < BH_PTP_MAX_SYNC_PENDING; ++i)
            if (e->sync_pending[i].used &&
                e->sync_pending[i].sync_seen &&
                e->sync_pending[i].follow_seen &&
                port_equal(&e->sync_pending[i].source, &pkt.source)) {
                s = &e->sync_pending[i];
                break;
            }
        if (!s) { ++e->rejected_out_of_order; d->used = false; return; }
        s->received_ns = (uint64_t)master_rx;
        try_complete(e, s, d, capture_monotonic_ns);
    } else if (pkt.type == BH_PTP_MSG_ANNOUNCE) {
        ++e->rejected_unsupported;
    }
}

void bh_ptp_engine_report(const bh_ptp_engine_t *e, uint64_t now_ns,
                          bh_ptp_report_t *out) {
    if (!e || !out) return;
    memset(out, 0, sizeof(*out));
    out->monotonic_ns = now_ns;
    if (!e->ever_accepted) {
        out->state = BH_PTP_STATE_UNSYNCED;
        out->legacy_quality = TIME_QUALITY_UNSYNCED;
        return;
    }
    uint64_t age = now_ns >= e->last_accept_ns
                       ? now_ns - e->last_accept_ns : UINT64_MAX;
    out->last_sample_age_ns = age;
    if (age <= e->cfg.source_stale_ns) {
        out->state = BH_PTP_STATE_ACCEPTED;
        out->legacy_quality = TIME_QUALITY_DISCIPLINED;
        out->have_offset = true;
    } else if (age <= e->cfg.max_holdover_ns) {
        out->state = BH_PTP_STATE_HOLDOVER;
        out->legacy_quality = TIME_QUALITY_LOCAL;
        out->holding_over = true;
    } else {
        out->state = BH_PTP_STATE_EXPIRED;
        out->legacy_quality = TIME_QUALITY_UNSYNCED;
        out->reference_lost = true;
    }
    out->offset_ns = e->filtered_offset_ns;
    out->estimated_drift_ppb = e->estimated_drift_ppb;
    out->uncertainty_ns = e->filtered_uncertainty_ns;
    if (out->holding_over) out->uncertainty_ns += age / 10u;
    if (e->history_count > 0u) {
        uint32_t idx = (e->history_head + BH_PTP_MAX_SAMPLES - 1u)
                       % BH_PTP_MAX_SAMPLES;
        out->path_delay_ns = e->history[idx].path_delay_ns;
    }
}

bool bh_ptp_engine_get_candidate(const bh_ptp_engine_t *e, uint64_t now_ns,
                                 bh_ptp_sample_t *out) {
    if (!e || !out || !e->ever_accepted || now_ns < e->last_accept_ns) return false;
    if (now_ns - e->last_accept_ns > e->cfg.max_holdover_ns) return false;
    uint32_t idx = (e->history_head + BH_PTP_MAX_SAMPLES - 1u)
                   % BH_PTP_MAX_SAMPLES;
    *out = e->history[idx];
    return true;
}
