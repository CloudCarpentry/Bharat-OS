#include "services/time_sync/ntp_client.h"
#include <limits.h>

#define NS_PER_SEC 1000000000ULL

static uint64_t sat_add_u64(uint64_t a, uint64_t b) {
    return (b > UINT64_MAX - a) ? UINT64_MAX : a + b;
}

static uint64_t sat_mul_u64(uint64_t a, uint64_t b) {
    if (a != 0u && b > UINT64_MAX / a) {
        return UINT64_MAX;
    }
    return a * b;
}

static uint64_t u64_from_i64_sat(int64_t v) {
    if (v <= 0) {
        return 0u;
    }
    return (uint64_t)v;
}

static int64_t abs_i64_sat(int64_t v) {
    if (v == INT64_MIN) {
        return INT64_MAX;
    }
    return v < 0 ? -v : v;
}

/* Compute abs(diff_ns) * 1e9 / dt_ns, saturating, without floating point. */
static int64_t drift_ppb_from_offsets(int64_t new_offset, int64_t old_offset,
                                      uint64_t dt_ns) {
    if (dt_ns == 0u) {
        return 0;
    }
    int64_t diff;
    if (!bh_ntp_sub_i64(new_offset, old_offset, &diff)) {
        return new_offset >= old_offset ? INT64_MAX : INT64_MIN;
    }
    uint64_t mag;
    bh_ntp_abs_i64(diff, &mag);
    if (mag > (uint64_t)INT64_MAX / 1000000000ULL) {
        return diff < 0 ? INT64_MIN : INT64_MAX;
    }
    uint64_t ppb = (mag * 1000000000ULL) / dt_ns;
    if (ppb > (uint64_t)INT64_MAX) {
        return diff < 0 ? INT64_MIN : INT64_MAX;
    }
    int64_t out = (int64_t)ppb;
    return diff < 0 ? -out : out;
}

/* ppb * elapsed_ns / 1e9, split into seconds and nanoseconds. */
static uint64_t scale_ppb_to_ns(uint64_t ppb, uint64_t elapsed_ns) {
    uint64_t sec = elapsed_ns / NS_PER_SEC;
    uint64_t nsec = elapsed_ns % NS_PER_SEC;
    uint64_t a = sat_add_u64(sat_mul_u64(sec, ppb),
                             sat_add_u64((nsec * ppb) / NS_PER_SEC, 0u));
    return a;
}

static uint64_t poll_interval_ns(uint8_t exponent) {
    if (exponent > 17u) {
        exponent = 17u;
    }
    return (1ULL << exponent) * NS_PER_SEC;
}

static uint64_t raw_delta_from_ns(uint64_t ns) {
    uint64_t sec = ns / NS_PER_SEC;
    uint64_t nsec = ns % NS_PER_SEC;
    return (sec << 32) | ((nsec << 32) / NS_PER_SEC);
}

static uint64_t add_signed_ns_to_ntp(uint64_t raw, int64_t delta_ns) {
    bool neg = delta_ns < 0;
    uint64_t mag;
    bh_ntp_abs_i64(delta_ns, &mag);
    uint64_t raw_delta = raw_delta_from_ns(mag);
    return neg ? (raw - raw_delta) : (raw + raw_delta);
}

static bool local_civil_at(const bh_ntp_client_t *client, uint64_t now_ns,
                           uint64_t *out_ntp) {
    uint64_t elapsed = now_ns >= client->init_monotonic_ns
                           ? now_ns - client->init_monotonic_ns
                           : 0u;
    uint64_t sec = elapsed / NS_PER_SEC;
    uint64_t nsec = elapsed % NS_PER_SEC;
    bh_ntp_civil_t c;
    c.seconds = client->cfg.local_unix_seconds;
    c.nanoseconds = client->cfg.local_unix_nanoseconds;
    if (sec > (uint64_t)INT64_MAX || !bh_ntp_add_i64(c.seconds, (int64_t)sec, &c.seconds)) {
        return false;
    }
    uint64_t total_ns = (uint64_t)c.nanoseconds + nsec;
    c.nanoseconds = (uint32_t)(total_ns % NS_PER_SEC);
    if (total_ns >= NS_PER_SEC) {
        if (!bh_ntp_add_i64(c.seconds, 1, &c.seconds)) {
            return false;
        }
    }
    return bh_ntp_from_civil(&c, 0u, out_ntp);
}

static void source_push_sample(bh_ntp_source_t *s, const bh_ntp_sample_t *sample) {
    s->history[s->history_head] = *sample;
    s->history_head = (s->history_head + 1u) % BH_NTP_SAMPLE_HISTORY;
    if (s->history_count < BH_NTP_SAMPLE_HISTORY) {
        s->history_count++;
    }
}

static void source_filter(bh_ntp_source_t *s) {
    if (s->history_count == 0u) {
        return;
    }
    uint64_t min_delay = UINT64_MAX;
    uint64_t max_delay = 0u;
    uint64_t max_disp = 0u;
    const bh_ntp_sample_t *best_sample = NULL;

    for (uint32_t i = 0u; i < s->history_count; i++) {
        const bh_ntp_sample_t *h = &s->history[i];
        uint64_t d = h->delay_ns < 0 ? 0u : (uint64_t)h->delay_ns;
        if (d < min_delay) {
            min_delay = d;
        }
        if (d > max_delay) {
            max_delay = d;
        }
        if (h->dispersion_ns > max_disp) {
            max_disp = h->dispersion_ns;
        }
        if (!best_sample || d < (uint64_t)best_sample->delay_ns ||
            (d == (uint64_t)best_sample->delay_ns &&
             h->dispersion_ns < best_sample->dispersion_ns)) {
            best_sample = h;
        }
    }
    if (!best_sample) {
        return;
    }
    s->filtered_offset_ns = best_sample->offset_ns;
    s->filtered_delay_ns = (uint64_t)best_sample->delay_ns;
    uint64_t spread = max_delay - min_delay;
    uint64_t base = best_sample->dispersion_ns > max_disp
                        ? best_sample->dispersion_ns
                        : max_disp;
    s->filtered_dispersion_ns = sat_add_u64(base, spread / 2u);
}

static uint64_t sample_dispersion(const bh_ntp_response_t *resp) {
    uint64_t root_disp = bh_ntp_fixed16_to_ns(resp->hdr.root_dispersion_raw);
    int64_t root_delay = 0;
    (void)bh_ntp_signed_fixed16_to_ns(resp->hdr.root_delay_raw, &root_delay);
    uint64_t delay_part = u64_from_i64_sat(root_delay) / 2u;
    uint64_t precision = bh_ntp_precision_to_ns(resp->hdr.precision);
    return sat_add_u64(sat_add_u64(root_disp, delay_part), precision);
}

static uint8_t count_fresh_sources(const bh_ntp_client_t *client, uint64_t now_ns) {
    uint8_t fresh = 0u;
    for (uint32_t i = 0u; i < client->source_count; i++) {
        const bh_ntp_source_t *s = &client->sources[i];
        if (s->ever_accepted && now_ns >= s->last_accept_ns &&
            (now_ns - s->last_accept_ns) <= client->cfg.source_stale_ns) {
            fresh++;
        }
    }
    return fresh;
}

static const bh_ntp_source_t *select_active_source(const bh_ntp_client_t *client,
                                                   uint64_t now_ns,
                                                   uint32_t *out_index) {
    const bh_ntp_source_t *best = NULL;
    uint32_t best_idx = UINT32_MAX;
    for (uint32_t i = 0u; i < client->source_count; i++) {
        const bh_ntp_source_t *s = &client->sources[i];
        if (!s->ever_accepted || now_ns < s->last_accept_ns ||
            (now_ns - s->last_accept_ns) > client->cfg.source_stale_ns) {
            continue;
        }
        if (!best) {
            best = s;
            best_idx = i;
            continue;
        }
        if (s->cfg.preference > best->cfg.preference ||
            (s->cfg.preference == best->cfg.preference &&
             s->filtered_dispersion_ns < best->filtered_dispersion_ns) ||
            (s->cfg.preference == best->cfg.preference &&
             s->filtered_dispersion_ns == best->filtered_dispersion_ns &&
             s->filtered_delay_ns < best->filtered_delay_ns)) {
            best = s;
            best_idx = i;
        }
    }
    if (out_index) {
        *out_index = best_idx;
    }
    return best;
}

static bool source_due(const bh_ntp_source_t *s, uint64_t now_ns) {
    if (s->request_outstanding) {
        return false;
    }
    if (now_ns < s->disabled_until_ns || now_ns < s->failed_until_ns) {
        return false;
    }
    return now_ns >= s->next_poll_ns;
}

static void handle_kod(bh_ntp_client_t *client, bh_ntp_source_t *s,
                       bh_ntp_kod_t kod, uint64_t now_ns) {
    s->request_outstanding = false;
    switch (kod) {
        case BH_NTP_KOD_RATE:
            s->kod_rate_count++;
            client->kod_rate_total++;
            if (s->poll_exponent < s->cfg.max_poll_exponent &&
                s->poll_exponent < 17u) {
                s->poll_exponent++;
            }
            s->next_poll_ns = sat_add_u64(now_ns, client->cfg.rate_limit_backoff_ns);
            break;
        case BH_NTP_KOD_DENY:
        case BH_NTP_KOD_RSTR:
        default:
            s->kod_deny_count++;
            client->kod_deny_total++;
            s->failed = true;
            s->disabled_until_ns = sat_add_u64(now_ns, client->cfg.deny_backoff_ns);
            s->failed_until_ns = s->disabled_until_ns;
            s->next_poll_ns = s->disabled_until_ns;
            break;
    }
}

static void process_response(bh_ntp_client_t *client, uint32_t source_index,
                             uint64_t now_ns, const uint8_t *buf, size_t len) {
    bh_ntp_source_t *s = &client->sources[source_index];
    bh_ntp_response_t resp;

    bh_ntp_status_t st = bh_ntp_parse_response(buf, len, &resp);
    if (st == BH_NTP_ERR_KOD) {
        if (!s->request_outstanding) {
            client->rejected_unsolicited++;
            return;
        }
        if (resp.hdr.originate_ts != s->request_tx_ntp) {
            client->rejected_stale++;
            return;
        }
        handle_kod(client, s, resp.kod, now_ns);
        return;
    }
    if (st == BH_NTP_ERR_KOD_UNSUPPORTED) {
        client->rejected_malformed++;
        return;
    }
    if (st != BH_NTP_OK) {
        client->rejected_malformed++;
        return;
    }
    if (!s->request_outstanding) {
        /* Unsolicited, duplicated or no matching outstanding request. */
        if (s->has_last_response && resp.hdr.transmit_ts <= s->last_response_xmit_ts) {
            client->rejected_duplicate++;
        } else {
            client->rejected_unsolicited++;
        }
        return;
    }
    if (resp.hdr.originate_ts != s->request_tx_ntp) {
        client->rejected_stale++;
        return;
    }
    if (s->has_last_response && resp.hdr.transmit_ts <= s->last_response_xmit_ts) {
        client->rejected_duplicate++;
        return;
    }
    if (resp.hdr.poll < client->cfg.min_accepted_poll ||
        resp.hdr.poll > client->cfg.max_accepted_poll) {
        client->rejected_malformed++;
        return;
    }

    uint64_t t4 = 0u;
    if (!local_civil_at(client, now_ns, &t4) || t4 <= s->request_tx_ntp) {
        client->rejected_stale++;
        return;
    }
    bh_ntp_offset_delay_t od;
    bh_ntp_arith_status_t ast = bh_ntp_compute_offset_delay(
        s->request_tx_ntp, resp.hdr.receive_ts, resp.hdr.transmit_ts, t4, &od);
    if (ast != BH_NTP_ARITH_OK) {
        client->rejected_implausible++;
        return;
    }
    if (od.delay_ns < 0 ||
        (uint64_t)od.delay_ns > client->cfg.max_roundtrip_delay_ns) {
        client->rejected_implausible++;
        return;
    }
    uint64_t offset_mag;
    bh_ntp_abs_i64(od.offset_ns, &offset_mag);
    if (offset_mag > client->cfg.max_abs_offset_ns) {
        client->rejected_implausible++;
        return;
    }
    if (s->has_last_offset) {
        int64_t step;
        bool step_ok = bh_ntp_sub_i64(od.offset_ns, s->last_offset_ns, &step);
        uint64_t step_mag = step_ok ? (uint64_t)abs_i64_sat(step) : UINT64_MAX;
        if (!step_ok || step_mag > client->cfg.max_offset_step_ns) {
            s->outlier_rejections++;
            client->rejected_outlier++;
            s->request_outstanding = false;
            s->next_poll_ns = sat_add_u64(now_ns, client->cfg.retry_interval_ns);
            return;
        }
    }

    bh_ntp_sample_t sample;
    sample.offset_ns = od.offset_ns;
    sample.delay_ns = od.delay_ns;
    sample.dispersion_ns = sample_dispersion(&resp);
    sample.receive_monotonic_ns = now_ns;
    sample.server_transmit_ntp = resp.hdr.transmit_ts;
    sample.poll = (uint8_t)resp.hdr.poll;
    sample.stratum = resp.hdr.stratum;

    if (s->has_last_offset && s->ever_accepted && now_ns > s->last_accept_ns) {
        s->estimated_drift_ppb = drift_ppb_from_offsets(
            od.offset_ns, s->last_offset_ns, now_ns - s->last_accept_ns);
    }
    source_push_sample(s, &sample);
    source_filter(s);
    s->last_offset_ns = od.offset_ns;
    s->has_last_offset = true;
    s->last_accept_ns = now_ns;
    s->ever_accepted = true;
    s->last_response_xmit_ts = resp.hdr.transmit_ts;
    s->has_last_response = true;
    s->accepted_samples++;
    s->request_outstanding = false;
    s->retry_count = 0u;
    s->failed = false;
    s->failed_until_ns = 0u;
    s->disabled_until_ns = 0u;
    s->next_poll_ns = sat_add_u64(now_ns, poll_interval_ns(s->poll_exponent));

    client->accepted_responses++;
    client->ever_accepted = true;
    client->last_accept_ns = now_ns;
    client->last_accept_source = source_index;
    client->last_offset_ns = od.offset_ns;
    client->last_drift_ppb = s->estimated_drift_ppb;
    client->last_dispersion_ns = s->filtered_dispersion_ns;
    client->last_delay_ns = s->filtered_delay_ns;
}

static void service_timeouts(bh_ntp_client_t *client, bh_ntp_source_t *s,
                             uint64_t now_ns) {
    if (!s->request_outstanding || now_ns < s->request_deadline_ns) {
        return;
    }
    s->request_outstanding = false;
    s->retry_count++;
    s->timeout_count++;
    client->timeouts++;

    uint64_t poll_ns = poll_interval_ns(s->poll_exponent);
    if (s->retry_count <= client->cfg.max_retries) {
        uint64_t backoff = client->cfg.retry_interval_ns;
        uint32_t shifts = s->retry_count - 1u;
        if (shifts > 10u) {
            shifts = 10u;
        }
        if (backoff > 0u && (UINT64_MAX >> shifts) >= backoff) {
            backoff <<= shifts;
        } else if (backoff > 0u) {
            backoff = UINT64_MAX;
        }
        uint64_t wait = backoff;
        if (backoff > poll_ns) {
            wait = poll_ns; /* poll interval caps retry delay */
        }
        s->next_poll_ns = sat_add_u64(now_ns, wait);
    } else {
        s->failed = true;
        s->failed_until_ns = sat_add_u64(now_ns, client->cfg.failed_source_cooldown_ns);
        s->next_poll_ns = sat_add_u64(now_ns, poll_ns);
        if (s->poll_exponent < s->cfg.max_poll_exponent &&
            s->poll_exponent < 17u) {
            s->poll_exponent++;
        }
    }
}

static void send_request(bh_ntp_client_t *client, uint32_t idx, uint64_t now_ns) {
    bh_ntp_source_t *s = &client->sources[idx];
    uint64_t tx_ntp = 0u;
    if (!local_civil_at(client, now_ns, &tx_ntp)) {
        s->next_poll_ns = sat_add_u64(now_ns, client->cfg.retry_interval_ns);
        return;
    }
    if (tx_ntp == client->last_tx_ntp) {
        tx_ntp++;
    }
    client->last_tx_ntp = tx_ntp;

    uint8_t packet[BH_NTP_PACKET_SIZE];
    bh_ntp_status_t st = bh_ntp_build_request(s->poll_exponent, tx_ntp, packet);
    if (st != BH_NTP_OK) {
        client->rejected_malformed++;
        return;
    }
    s->request_tx_ntp = tx_ntp;
    s->request_sent_ns = now_ns;
    s->request_deadline_ns = sat_add_u64(now_ns, client->cfg.response_timeout_ns);
    s->request_outstanding = true;
    client->requests_sent++;
    if (client->transport.send) {
        int rc = client->transport.send(client->transport.ctx, now_ns,
                                        s->cfg.address, s->cfg.port,
                                        packet, sizeof(packet));
        if (rc != 0) {
            /* Treat transport send failure like immediate timeout. */
            s->request_deadline_ns = now_ns;
        }
    }
}

bh_ntp_client_config_t bh_ntp_client_default_config(void) {
    bh_ntp_client_config_t c;
    for (uint32_t i = 0u; i < BH_NTP_MAX_SOURCES; i++) {
        c.sources[i].address = 0u;
        c.sources[i].port = 123u;
        c.sources[i].preference = 0;
        c.sources[i].poll_exponent = 6u;
        c.sources[i].max_poll_exponent = 10u;
    }
    c.source_count = 0u;
    c.local_unix_seconds = 0;
    c.local_unix_nanoseconds = 0u;
    c.response_timeout_ns = 2ULL * NS_PER_SEC;
    c.retry_interval_ns = 1ULL * NS_PER_SEC;
    c.max_retries = 3u;
    c.source_stale_ns = 300ULL * NS_PER_SEC;
    c.max_holdover_ns = 600ULL * NS_PER_SEC;
    c.max_roundtrip_delay_ns = 2ULL * NS_PER_SEC;
    c.max_abs_offset_ns = 1000000ULL * 1000000000ULL;
    c.max_offset_step_ns = 60ULL * 1000000000ULL;
    c.max_source_disagreement_ns = 1000000ULL; /* 1 ms */
    c.max_uncertainty_ns = 50ULL * 1000000ULL; /* 50 ms */
    c.holdover_drift_ppb = 100000;             /* 100 ppm bound */
    c.holdover_aging_ppb_per_s = 1u;
    c.rate_limit_backoff_ns = 60ULL * NS_PER_SEC;
    c.deny_backoff_ns = 3600ULL * NS_PER_SEC;
    c.failed_source_cooldown_ns = 60ULL * NS_PER_SEC;
    c.min_accepted_poll = 4u;
    c.max_accepted_poll = 17u;
    return c;
}

bool bh_ntp_client_init(bh_ntp_client_t *client,
                        const bh_ntp_client_config_t *cfg,
                        const bh_ntp_transport_t *transport,
                        uint64_t init_monotonic_ns) {
    if (!client || !cfg || !transport) {
        return false;
    }
    if (cfg->source_count == 0u || cfg->source_count > BH_NTP_MAX_SOURCES) {
        return false;
    }
    if (cfg->response_timeout_ns == 0u || cfg->retry_interval_ns == 0u) {
        return false;
    }
    if (cfg->min_accepted_poll > cfg->max_accepted_poll) {
        return false;
    }

    for (uint32_t i = 0u; i < sizeof(*client); i++) {
        ((uint8_t *)client)[i] = 0u;
    }
    client->cfg = *cfg;
    client->transport = *transport;
    client->init_monotonic_ns = init_monotonic_ns;
    client->source_count = cfg->source_count;
    client->active_source = UINT32_MAX;

    for (uint32_t i = 0u; i < cfg->source_count; i++) {
        const bh_ntp_source_config_t *sc = &cfg->sources[i];
        if (sc->poll_exponent < 4u || sc->poll_exponent > 17u ||
            sc->max_poll_exponent < sc->poll_exponent ||
            sc->max_poll_exponent > 17u) {
            return false;
        }
        bh_ntp_source_t *s = &client->sources[i];
        s->cfg = *sc;
        s->poll_exponent = sc->poll_exponent;
        s->next_poll_ns = init_monotonic_ns;
    }
    return true;
}

static void receive_pending(bh_ntp_client_t *client, uint64_t now_ns) {
    for (uint32_t guard = 0u; guard < 32u; guard++) {
        uint32_t addr = 0u;
        uint16_t port = 0u;
        uint8_t buf[BH_NTP_PACKET_SIZE + 16u];
        size_t len = 0u;
        if (!client->transport.recv) {
            return;
        }
        int rc = client->transport.recv(client->transport.ctx, now_ns, &addr, &port,
                                        buf, sizeof(buf), &len);
        if (rc <= 0) {
            return;
        }
        uint32_t match = UINT32_MAX;
        for (uint32_t i = 0u; i < client->source_count; i++) {
            if (client->sources[i].cfg.address == addr &&
                client->sources[i].cfg.port == port) {
                match = i;
                break;
            }
        }
        if (match == UINT32_MAX) {
            client->rejected_unsolicited++;
            continue;
        }
        process_response(client, match, now_ns, buf, len);
    }
}

void bh_ntp_client_poll(bh_ntp_client_t *client, uint64_t now_ns) {
    if (!client) {
        return;
    }
    receive_pending(client, now_ns);
    for (uint32_t i = 0u; i < client->source_count; i++) {
        bh_ntp_source_t *s = &client->sources[i];
        service_timeouts(client, s, now_ns);
        if (s->failed && now_ns >= s->failed_until_ns &&
            now_ns >= s->disabled_until_ns) {
            s->failed = false;
            s->retry_count = 0u;
        }
        if (source_due(s, now_ns)) {
            send_request(client, i, now_ns);
        }
    }
}

static uint64_t holdover_uncertainty(const bh_ntp_client_t *client,
                                     uint64_t base_uncertainty,
                                     uint64_t elapsed_ns) {
    uint64_t drift = client->cfg.holdover_drift_ppb;
    uint64_t drift_part = scale_ppb_to_ns(drift, elapsed_ns);
    uint64_t sec = elapsed_ns / NS_PER_SEC;
    uint64_t aging = sat_mul_u64(client->cfg.holdover_aging_ppb_per_s,
                                 sat_mul_u64(sec, sec));
    return sat_add_u64(sat_add_u64(base_uncertainty, drift_part), aging);
}

static time_quality_t map_legacy_quality(bh_ntp_state_t state) {
    switch (state) {
        case BH_NTP_STATE_ACCEPTED:
            return TIME_QUALITY_DISCIPLINED;
        case BH_NTP_STATE_UNSYNCED:
            return TIME_QUALITY_UNSYNCED;
        default:
            return TIME_QUALITY_LOCAL;
    }
}

void bh_ntp_client_report(const bh_ntp_client_t *client, uint64_t now_ns,
                          bh_ntp_report_t *out) {
    if (!out) {
        return;
    }
    for (uint32_t i = 0u; i < sizeof(*out); i++) {
        ((uint8_t *)out)[i] = 0u;
    }
    out->unauthenticated = true;
    out->monotonic_ns = now_ns;
    out->active_source = UINT32_MAX;
    out->state = BH_NTP_STATE_UNSYNCED;

    if (!client) {
        out->legacy_quality = TIME_QUALITY_UNSYNCED;
        return;
    }

    uint8_t fresh = count_fresh_sources(client, now_ns);
    out->fresh_sources = fresh;

    int64_t min_offset = 0;
    int64_t max_offset = 0;
    bool have_bounds = false;
    for (uint32_t i = 0u; i < client->source_count; i++) {
        const bh_ntp_source_t *s = &client->sources[i];
        if (!s->ever_accepted || now_ns < s->last_accept_ns ||
            (now_ns - s->last_accept_ns) > client->cfg.source_stale_ns) {
            continue;
        }
        if (!have_bounds) {
            min_offset = s->filtered_offset_ns;
            max_offset = s->filtered_offset_ns;
            have_bounds = true;
        } else {
            if (s->filtered_offset_ns < min_offset) {
                min_offset = s->filtered_offset_ns;
            }
            if (s->filtered_offset_ns > max_offset) {
                max_offset = s->filtered_offset_ns;
            }
        }
    }

    uint64_t disagreement = 0u;
    if (have_bounds) {
        int64_t spread;
        if (bh_ntp_sub_i64(max_offset, min_offset, &spread) && spread >= 0) {
            disagreement = (uint64_t)spread;
        } else {
            disagreement = UINT64_MAX;
        }
    }
    out->disagreement_ns = disagreement;
    out->disagreement = fresh > 0u && disagreement > client->cfg.max_source_disagreement_ns;

    uint32_t active_idx = UINT32_MAX;
    const bh_ntp_source_t *active = select_active_source(client, now_ns, &active_idx);
    out->active_source = active_idx;

    if (client->ever_accepted) {
        out->last_sample_age_ns = now_ns >= client->last_accept_ns
                                      ? now_ns - client->last_accept_ns
                                      : 0u;
    }

    if (fresh > 0u && active) {
        if (out->disagreement) {
            /* Do not fabricate consensus when sources disagree. */
            out->state = BH_NTP_STATE_DEGRADED;
            out->have_offset = false;
            out->estimated_drift_ppb = active->estimated_drift_ppb;
            out->uncertainty_ns = holdover_uncertainty(
                client, active->filtered_dispersion_ns, out->last_sample_age_ns);
            out->dispersion_ns = active->filtered_dispersion_ns;
            out->roundtrip_delay_ns = active->filtered_delay_ns;
        } else {
            out->have_offset = true;
            out->offset_ns = active->filtered_offset_ns;
            out->estimated_drift_ppb = active->estimated_drift_ppb;
            out->dispersion_ns = active->filtered_dispersion_ns;
            out->roundtrip_delay_ns = active->filtered_delay_ns;
            uint64_t age = out->last_sample_age_ns;
            out->uncertainty_ns = holdover_uncertainty(
                client, active->filtered_dispersion_ns, age);
            out->state = BH_NTP_STATE_ACCEPTED;
            if (out->uncertainty_ns > client->cfg.max_uncertainty_ns) {
                out->state = BH_NTP_STATE_DEGRADED;
            }
        }
    } else if (client->ever_accepted) {
        uint64_t elapsed = out->last_sample_age_ns;
        uint64_t base = client->last_dispersion_ns;
        uint64_t uncertainty = holdover_uncertainty(client, base, elapsed);
        out->uncertainty_ns = uncertainty;
        out->dispersion_ns = client->last_dispersion_ns;
        out->roundtrip_delay_ns = client->last_delay_ns;
        out->estimated_drift_ppb = client->last_drift_ppb;
        if (elapsed <= client->cfg.max_holdover_ns &&
            uncertainty <= client->cfg.max_uncertainty_ns) {
            out->state = BH_NTP_STATE_HOLDOVER;
            out->holding_over = true;
            out->have_offset = true;
            out->offset_ns = client->last_offset_ns;
        } else {
            out->state = BH_NTP_STATE_EXPIRED;
            out->have_offset = false;
        }
    } else {
        /* No accepted reference has ever been seen. */
        out->state = client->requests_sent > 0u ? BH_NTP_STATE_LOCAL
                                                : BH_NTP_STATE_UNSYNCED;
    }
    out->legacy_quality = map_legacy_quality(out->state);
}

bool bh_ntp_client_get_candidate(const bh_ntp_client_t *client, uint64_t now_ns,
                                 bh_ntp_candidate_t *out) {
    if (!out) {
        return false;
    }
    for (uint32_t i = 0u; i < sizeof(*out); i++) {
        ((uint8_t *)out)[i] = 0u;
    }
    out->unauthenticated = true;
    out->monotonic_ns = now_ns;
    if (!client) {
        return false;
    }
    bh_ntp_report_t rep;
    bh_ntp_client_report(client, now_ns, &rep);
    out->state = rep.state;
    out->legacy_quality = rep.legacy_quality;
    out->source_index = rep.active_source;
    out->offset_ns = rep.offset_ns;
    out->drift_ppb = rep.estimated_drift_ppb;
    out->uncertainty_ns = rep.uncertainty_ns;
    if (!rep.have_offset) {
        return false;
    }

    uint64_t local_ntp = 0u;
    if (!local_civil_at(client, now_ns, &local_ntp)) {
        return false;
    }
    uint64_t adjusted = add_signed_ns_to_ntp(local_ntp, rep.offset_ns);
    uint8_t era = 0u;
    int64_t ref_sec = client->cfg.local_unix_seconds +
                      (int64_t)((now_ns >= client->init_monotonic_ns
                                     ? now_ns - client->init_monotonic_ns
                                     : 0u) /
                                NS_PER_SEC);
    bh_ntp_civil_t civil;
    if (!bh_ntp_resolve_era(adjusted, ref_sec, 3660ULL * 86400ULL, &era, &civil)) {
        return false;
    }
    out->estimated_civil_time = civil;
    out->valid = true;
    return true;
}
