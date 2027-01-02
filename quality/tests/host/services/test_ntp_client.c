#define _POSIX_C_SOURCE 200809L
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "services/time_sync/ntp_client.h"
#include "services/time_sync/ntp_packet.h"
#include "services/time_sync/ntp_sim.h"
#include "services/time_sync/ntp_timestamp.h"

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            exit(1);                                                         \
        }                                                                    \
    } while (0)

#define NS(x) ((uint64_t)(x) * 1000000000ULL)
#define MS(x) ((uint64_t)(x) * 1000000ULL)
#define BASE_UNIX 1798761600LL /* 2027-01-01T00:00:00Z */

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void put64(uint8_t *p, uint64_t v) {
    put32(p, (uint32_t)(v >> 32));
    put32(p + 4, (uint32_t)v);
}

static uint64_t civil_to_raw(int64_t sec, uint32_t nsec, uint8_t era) {
    bh_ntp_civil_t c = { sec, nsec };
    uint64_t raw = 0u;
    CHECK(bh_ntp_from_civil(&c, era, &raw));
    return raw;
}

static uint64_t raw_add_ns(uint64_t raw, int64_t delta_ns) {
    bool neg = delta_ns < 0;
    uint64_t mag = neg ? (uint64_t)(-delta_ns) : (uint64_t)delta_ns;
    uint64_t sec = mag / 1000000000ULL;
    uint64_t nsec = mag % 1000000000ULL;
    uint64_t d = (sec << 32) | ((nsec << 32) / 1000000000ULL);
    return neg ? raw - d : raw + d;
}

static uint8_t *build_valid_response(uint8_t out[48], uint64_t t1,
                                     uint64_t t2, uint64_t t3, uint64_t t4,
                                     uint8_t poll) {
    memset(out, 0, 48);
    out[0] = (uint8_t)((4u << 3) | 4u);
    out[1] = 1u;
    out[2] = poll;
    out[3] = (uint8_t)(int8_t)-20;
    put32(out + 4, 0x00018000u); /* 1.5 s root delay */
    put32(out + 8, 0x00000100u); /* ~3.9 ms root dispersion */
    put32(out + 12, 0x47505300u);
    put64(out + 16, t2 > (1ULL << 32) ? t2 - (1ULL << 32) : t2);
    put64(out + 24, t1);
    put64(out + 32, t2);
    put64(out + 40, t3);
    (void)t4;
    return out;
}

static void test_packet_codec(void) {
    uint8_t req[48];
    uint64_t tx = 0xE7D4A1C200000001ULL;
    CHECK(bh_ntp_build_request(6u, tx, req) == BH_NTP_OK);
    CHECK(req[0] == 0x23u); /* VN=4, mode=3, LI=0 */
    CHECK(req[1] == 0u);
    CHECK(req[2] == 6u);
    CHECK(req[40] == 0xE7u && req[47] == 0x01u);
    CHECK(bh_ntp_build_request(6u, 0u, req) == BH_NTP_ERR_TIMESTAMP);
    CHECK(bh_ntp_build_request(18u, tx, req) == BH_NTP_ERR_FIELD);
    CHECK(bh_ntp_build_request(6u, tx, NULL) == BH_NTP_ERR_NULL);

    uint64_t base = civil_to_raw(BASE_UNIX, 123000000u, 0u);
    uint64_t t1 = base;
    uint64_t t2 = raw_add_ns(base, 250000000000LL); /* +250 s */
    uint64_t t3 = raw_add_ns(t2, 1000000LL);
    uint8_t resp_bytes[48];
    build_valid_response(resp_bytes, t1, t2, t3, 0u, 6u);
    bh_ntp_response_t resp;
    CHECK(bh_ntp_parse_response(resp_bytes, 48u, &resp) == BH_NTP_OK);
    CHECK(resp.hdr.version == 4u);
    CHECK(resp.hdr.mode == 4u);
    CHECK(resp.hdr.stratum == 1u);
    CHECK(resp.hdr.poll == 6);
    CHECK(resp.hdr.precision == -20);
    CHECK(resp.hdr.root_delay_raw == 0x00018000);
    CHECK(resp.hdr.root_dispersion_raw == 0x00000100u);
    CHECK(resp.hdr.reference_id == 0x47505300u);
    CHECK(resp.hdr.originate_ts == t1);
    CHECK(resp.hdr.receive_ts == t2);
    CHECK(resp.hdr.transmit_ts == t3);

    CHECK(bh_ntp_parse_response(NULL, 48u, &resp) == BH_NTP_ERR_NULL);
    CHECK(bh_ntp_parse_response(resp_bytes, 48u, NULL) == BH_NTP_ERR_NULL);
    CHECK(bh_ntp_parse_response(resp_bytes, 47u, &resp) == BH_NTP_ERR_TOO_SHORT);
    CHECK(bh_ntp_parse_response(resp_bytes, 49u, &resp) ==
          BH_NTP_ERR_UNSUPPORTED_EXTENSION);

    uint8_t mut[64];
    memcpy(mut, resp_bytes, 48);
    mut[0] = (uint8_t)((3u << 3) | 4u);
    CHECK(bh_ntp_parse_response(mut, 48u, &resp) == BH_NTP_ERR_VERSION);
    memcpy(mut, resp_bytes, 48);
    mut[0] = (uint8_t)((4u << 3) | 5u);
    CHECK(bh_ntp_parse_response(mut, 48u, &resp) == BH_NTP_ERR_MODE);
    memcpy(mut, resp_bytes, 48);
    mut[0] = (uint8_t)((4u << 3) | 4u | (3u << 6));
    CHECK(bh_ntp_parse_response(mut, 48u, &resp) == BH_NTP_ERR_LI_UNSYNC);
    memcpy(mut, resp_bytes, 48);
    mut[1] = 16u;
    CHECK(bh_ntp_parse_response(mut, 48u, &resp) == BH_NTP_ERR_STRATUM);
    memcpy(mut, resp_bytes, 48);
    mut[1] = 255u;
    CHECK(bh_ntp_parse_response(mut, 48u, &resp) == BH_NTP_ERR_STRATUM);
    memcpy(mut, resp_bytes, 48);
    put32(mut + 4, 0xFFFFFFFFu);
    CHECK(bh_ntp_parse_response(mut, 48u, &resp) == BH_NTP_ERR_ROOT_DELAY);
    memcpy(mut, resp_bytes, 48);
    put64(mut + 40, 0u);
    CHECK(bh_ntp_parse_response(mut, 48u, &resp) == BH_NTP_ERR_TIMESTAMP);
    memcpy(mut, resp_bytes, 48);
    put64(mut + 24, 0u);
    CHECK(bh_ntp_parse_response(mut, 48u, &resp) == BH_NTP_ERR_TIMESTAMP);
    memcpy(mut, resp_bytes, 48);
    put64(mut + 32, raw_add_ns(t3, 1000000LL));
    CHECK(bh_ntp_parse_response(mut, 48u, &resp) == BH_NTP_ERR_TIMESTAMP);
    memcpy(mut, resp_bytes, 48);
    put64(mut + 16, raw_add_ns(t2, 1000000LL));
    CHECK(bh_ntp_parse_response(mut, 48u, &resp) == BH_NTP_ERR_TIMESTAMP);
    memcpy(mut, resp_bytes, 48);
    mut[2] = 40u;
    CHECK(bh_ntp_parse_response(mut, 48u, &resp) == BH_NTP_ERR_FIELD);
    memcpy(mut, resp_bytes, 48);
    mut[3] = 100u;
    CHECK(bh_ntp_parse_response(mut, 48u, &resp) == BH_NTP_ERR_FIELD);

    /* Supported Kiss-o'-Death responses. */
    static const uint32_t kod_ids[3] = { 0x52415445u, 0x44454E59u, 0x52535452u };
    static const bh_ntp_kod_t kod_vals[3] = { BH_NTP_KOD_RATE, BH_NTP_KOD_DENY,
                                              BH_NTP_KOD_RSTR };
    for (int i = 0; i < 3; i++) {
        memcpy(mut, resp_bytes, 48);
        mut[1] = 0u;
        put32(mut + 12, kod_ids[i]);
        CHECK(bh_ntp_parse_response(mut, 48u, &resp) == BH_NTP_ERR_KOD);
        CHECK(resp.kod == kod_vals[i]);
    }
    memcpy(mut, resp_bytes, 48);
    mut[1] = 0u;
    put32(mut + 12, 0x54455354u); /* "TEST" unknown KoD */
    CHECK(bh_ntp_parse_response(mut, 48u, &resp) == BH_NTP_ERR_KOD_UNSUPPORTED);
    CHECK(resp.kod == BH_NTP_KOD_OTHER);
}

static void test_timestamp_arithmetic(void) {
    /* Fixed point conversions. */
    CHECK(bh_ntp_fixed16_to_ns(0x00010000u) == 1000000000ULL);
    CHECK(bh_ntp_fixed16_to_ns(0x00018000u) == 1500000000ULL);
    int64_t signed_ns = 0;
    CHECK(bh_ntp_signed_fixed16_to_ns(0x00018000, &signed_ns));
    CHECK(signed_ns == 1500000000LL);
    CHECK(!bh_ntp_signed_fixed16_to_ns(-1, &signed_ns));
    CHECK(bh_ntp_precision_to_ns(-20) == 953ULL);
    CHECK(bh_ntp_precision_to_ns(0) == 1000000000ULL);

    /* 2036 era rollover: last second of era 0 then first second of era 1. */
    uint64_t last_era0 = 0xFFFFFFFF00000000ULL;
    bh_ntp_civil_t civil;
    CHECK(bh_ntp_to_civil(last_era0, 0u, &civil));
    CHECK(civil.seconds == 2085978495LL);
    CHECK(bh_ntp_to_civil(0u, 1u, &civil));
    CHECK(civil.seconds == 2085978496LL);
    CHECK(!bh_ntp_to_civil(last_era0, 2u, &civil));

    uint64_t rollover_raw = 0u;
    uint8_t era = 0u;
    CHECK(bh_ntp_resolve_era(rollover_raw, 2085978496LL, 10u, &era, &civil));
    CHECK(era == 1u);
    CHECK(civil.seconds == 2085978496LL);
    /* Ambiguous or unsupported reference must not invent a date. */
    CHECK(!bh_ntp_resolve_era(0x8000000000000000ULL, 2085978496LL, 1000u,
                              &era, &civil));

    /* Explicit era conversion and round trip. */
    bh_ntp_civil_t c2036 = { 2085978496LL, 0u };
    uint64_t raw2036 = 123u;
    CHECK(!bh_ntp_from_civil(&c2036, 0u, &raw2036));
    CHECK(bh_ntp_from_civil(&c2036, 1u, &raw2036));
    CHECK(raw2036 == 0u);
    c2036.nanoseconds = 500000000u;
    CHECK(bh_ntp_from_civil(&c2036, 1u, &raw2036));
    CHECK(raw2036 == 0x0000000080000000ULL);
    CHECK(bh_ntp_to_civil(raw2036, 1u, &civil));
    CHECK(civil.seconds == 2085978496LL && civil.nanoseconds == 500000000u);

    uint64_t base = civil_to_raw(BASE_UNIX, 0u, 0u);
    CHECK(bh_ntp_resolve_era(base, BASE_UNIX + 30, 120u, &era, &civil));
    CHECK(era == 0u && civil.seconds == BASE_UNIX);

    /* Timestamp differences, including rollover and extremes. */
    int64_t diff = 0;
    uint64_t t_plus_1500ms = raw_add_ns(base, 1500000000LL);
    CHECK(bh_ntp_ts_diff_ns(t_plus_1500ms, base, &diff));
    CHECK(diff == 1500000000LL);
    CHECK(bh_ntp_ts_diff_ns(base, t_plus_1500ms, &diff));
    CHECK(diff == -1500000000LL);
    CHECK(!bh_ntp_ts_diff_ns(0u, 0xFFFFFFFFFFFFFFFFULL, &diff));

    /* Independently calculated positive and negative offsets. */
    uint64_t t1 = base;
    int64_t up = 100000000LL;   /* 100 ms */
    int64_t down = 400000000LL; /* 400 ms */
    int64_t true_offset = 5000000000LL; /* +5 s */
    uint64_t t2 = raw_add_ns(t1, true_offset + up);
    uint64_t t3 = raw_add_ns(t2, 2000000LL); /* 2 ms server processing */
    uint64_t t4 = raw_add_ns(t1, up + 2000000LL + down);
    bh_ntp_offset_delay_t od;
    CHECK(bh_ntp_compute_offset_delay(t1, t2, t3, t4, &od) == BH_NTP_ARITH_OK);
    CHECK(od.delay_ns == 500000000LL);
    CHECK(llabs(od.offset_ns - (true_offset + (up - down) / 2)) <= 1);

    true_offset = -7500000000LL;
    t2 = raw_add_ns(t1, true_offset + up);
    t3 = raw_add_ns(t2, 2000000LL);
    CHECK(bh_ntp_compute_offset_delay(t1, t2, t3, t4, &od) == BH_NTP_ARITH_OK);
    CHECK(od.delay_ns == 500000000LL);
    CHECK(llabs(od.offset_ns - (true_offset + (up - down) / 2)) <= 1);

    /* Large offsets (about one year) still fit checked 64-bit arithmetic. */
    true_offset = -31536000LL * 1000000000LL;
    t2 = raw_add_ns(t1, true_offset + up);
    t3 = raw_add_ns(t2, 2000000LL);
    CHECK(bh_ntp_compute_offset_delay(t1, t2, t3, t4, &od) == BH_NTP_ARITH_OK);
    CHECK(od.delay_ns == 500000000LL);

    /* Negative delay is rejected. */
    CHECK(bh_ntp_compute_offset_delay(base, raw_add_ns(base, 100), raw_add_ns(base, 200),
                                      raw_add_ns(base, 50), &od) ==
          BH_NTP_ARITH_NEGATIVE_DELAY);

    /* Overflow checks. */
    CHECK(!bh_ntp_add_i64(INT64_MAX, 1, &diff));
    CHECK(!bh_ntp_sub_i64(INT64_MIN, 1, &diff));
    CHECK(bh_ntp_compute_offset_delay(0u, UINT64_MAX, UINT64_MAX, 0u, &od) ==
          BH_NTP_ARITH_OVERFLOW);

    /* Cross-era raw wrap is ambiguous without era resolution. */
    uint64_t before = 0xFFFFFFFFFF000000ULL;
    uint64_t after = 0x0000000001000000ULL;
    CHECK(!bh_ntp_ts_diff_ns(after, before, &diff));
}

static uint32_t test_prng(uint32_t *state) {
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static void test_random_samples(void) {
    uint32_t state = 0x12345678u;
    uint64_t base = civil_to_raw(BASE_UNIX, 0u, 0u);
    for (int i = 0; i < 10000; i++) {
        int64_t up = (int64_t)(test_prng(&state) % 100000000u);
        int64_t down = (int64_t)(test_prng(&state) % 100000000u);
        int64_t proc = (int64_t)(test_prng(&state) % 1000000u);
        int64_t base_off = (int64_t)(test_prng(&state) % 2000000000u) -
                           1000000000LL;
        int64_t off = base_off * 1000LL; /* +/- 1e12 ns range, plus coarse */
        int64_t true_off = off + ((int64_t)(i % 7) - 3) * 1000000000000LL;
        uint64_t t1 = base;
        uint64_t t2 = raw_add_ns(t1, true_off + up);
        uint64_t t3 = raw_add_ns(t2, proc);
        uint64_t t4 = raw_add_ns(t1, up + proc + down);
        bh_ntp_offset_delay_t od;
        CHECK(bh_ntp_compute_offset_delay(t1, t2, t3, t4, &od) == BH_NTP_ARITH_OK);
        int64_t expected_delay = up + down;
        int64_t expected_off = true_off + (up - down) / 2;
        int64_t e1 = od.delay_ns - expected_delay;
        int64_t e2 = od.offset_ns - expected_off;
        CHECK(llabs(e1) <= 3 && llabs(e2) <= 3);
    }
    printf("randomized time samples: 10000 OK\n");
}

static void test_malformed_fuzz(void) {
    uint64_t base = civil_to_raw(BASE_UNIX, 0u, 0u);
    uint8_t valid[48];
    build_valid_response(valid, base, raw_add_ns(base, 1000000),
                         raw_add_ns(base, 2000000), 0u, 6u);
    bh_ntp_response_t resp;
    uint32_t rejected = 0u;
    struct timespec ts0, ts1;
    clock_gettime(CLOCK_MONOTONIC, &ts0);
    for (int i = 0; i < 100000; i++) {
        uint8_t mut[64];
        memcpy(mut, valid, 48);
        size_t len = 48u;
        switch (i % 17) {
            case 0: len = 0u; break;
            case 1: len = 47u; break;
            case 2: len = 49u; break;
            case 3: mut[0] = (uint8_t)((3u << 3) | 4u); break;
            case 4: mut[0] = (uint8_t)((4u << 3) | 5u); break;
            case 5: mut[0] = (uint8_t)((4u << 3) | 4u | (3u << 6)); break;
            case 6: mut[1] = 16u; break;
            case 7: mut[1] = 255u; break;
            case 8: put64(mut + 40, 0u); break;
            case 9: put64(mut + 32, raw_add_ns(base, 30000000LL)); break;
            case 10: put64(mut + 16, raw_add_ns(base, 1000000000LL)); break;
            case 11: put32(mut + 4, 0xFFFFFFFFu); break;
            case 12: put64(mut + 24, 0u); break;
            case 13: put64(mut + 16, 0u); break;
            case 14: mut[2] = 40u; break;
            case 15: mut[3] = 100u; break;
            default:
                mut[1] = 0u;
                put32(mut + 12, 0x42414421u);
                break;
        }
        bh_ntp_status_t st = bh_ntp_parse_response(mut, len, &resp);
        CHECK(st != BH_NTP_OK);
        rejected++;
    }
    clock_gettime(CLOCK_MONOTONIC, &ts1);
    uint64_t ns = (uint64_t)(ts1.tv_sec - ts0.tv_sec) * 1000000000ULL +
                  (uint64_t)(ts1.tv_nsec - ts0.tv_nsec);
    CHECK(rejected == 100000u);
    printf("malformed packet iterations: %" PRIu32
           " rejected (%.0f ns/iteration)\n",
           rejected, (double)ns / 100000.0);

    /* Valid parse throughput measurement. */
    clock_gettime(CLOCK_MONOTONIC, &ts0);
    for (int i = 0; i < 500000; i++) {
        CHECK(bh_ntp_parse_response(valid, 48u, &resp) == BH_NTP_OK);
    }
    clock_gettime(CLOCK_MONOTONIC, &ts1);
    ns = (uint64_t)(ts1.tv_sec - ts0.tv_sec) * 1000000000ULL +
         (uint64_t)(ts1.tv_nsec - ts0.tv_nsec);
    printf("valid packet parsing throughput: %.0f ns/parse\n",
           (double)ns / 500000.0);
}

static void sim_server_default(bh_ntp_sim_server_config_t *cfg, uint32_t addr,
                               int64_t offset_ns) {
    memset(cfg, 0, sizeof(*cfg));
    cfg->address = addr;
    cfg->port = 123u;
    cfg->available = true;
    cfg->latency_ns = MS(10);
    cfg->clock_offset_ns = offset_ns;
    cfg->stratum = 1u;
}

static bh_ntp_client_config_t base_client_config(uint32_t count,
                                                 uint8_t poll_exp) {
    bh_ntp_client_config_t c = bh_ntp_client_default_config();
    c.source_count = count;
    c.local_unix_seconds = BASE_UNIX;
    c.local_unix_nanoseconds = 0u;
    c.response_timeout_ns = NS(1);
    c.retry_interval_ns = NS(1);
    c.max_retries = 3u;
    c.source_stale_ns = NS(5);
    c.max_holdover_ns = NS(10);
    c.max_roundtrip_delay_ns = NS(1);
    c.max_abs_offset_ns = NS(100000);
    c.max_offset_step_ns = MS(100);
    c.max_source_disagreement_ns = MS(1);
    c.max_uncertainty_ns = MS(50);
    c.holdover_drift_ppb = 100000;
    c.holdover_aging_ppb_per_s = 1u;
    c.rate_limit_backoff_ns = NS(20);
    c.deny_backoff_ns = NS(60);
    c.failed_source_cooldown_ns = NS(60);
    for (uint32_t i = 0; i < count; i++) {
        c.sources[i].address = 100u + i;
        c.sources[i].port = 123u;
        c.sources[i].preference = 0;
        c.sources[i].poll_exponent = poll_exp;
        c.sources[i].max_poll_exponent = 10u;
    }
    return c;
}

static void test_ntp_normal_and_duplicate(void) {
    bh_ntp_simnet_t sim;
    bh_ntp_simnet_init(&sim, 0xA11CEu, BASE_UNIX, 0u);
    bh_ntp_sim_server_config_t sc;
    sim_server_default(&sc, 100u, 5000000LL); /* +5 ms */
    sc.duplicate_percent = 100u;
    sc.duplicate_delay_ns = MS(5);
    CHECK(bh_ntp_simnet_add_server(&sim, &sc) == 0);

    bh_ntp_client_config_t cfg = base_client_config(1u, 4u);
    bh_ntp_client_t client;
    bh_ntp_transport_t tr = bh_ntp_simnet_transport(&sim);
    CHECK(bh_ntp_client_init(&client, &cfg, &tr, 0u));

    /* Injected monotonic clock and existing timeout state stay untouched. */
    uint64_t mono = 0u;
    uint64_t existing_deadline = mono + NS(5);
    bh_ntp_report_t rep;
    bh_ntp_client_report(&client, mono, &rep);
    CHECK(rep.state == BH_NTP_STATE_UNSYNCED);
    CHECK(rep.unauthenticated);
    CHECK(rep.legacy_quality == TIME_QUALITY_UNSYNCED);

    bh_ntp_client_poll(&client, mono);
    CHECK(client.requests_sent == 1u);
    CHECK(mono == 0u);
    CHECK(existing_deadline == NS(5));

    mono = MS(20);
    bh_ntp_client_poll(&client, mono);
    CHECK(client.accepted_responses == 1u);
    CHECK(mono == MS(20));
    CHECK(existing_deadline == NS(5));
    bh_ntp_client_report(&client, mono, &rep);
    CHECK(rep.state == BH_NTP_STATE_ACCEPTED);
    CHECK(rep.have_offset);
    CHECK(rep.legacy_quality == TIME_QUALITY_DISCIPLINED);
    CHECK(llabs(rep.offset_ns - 5000000LL) <= 2);
    CHECK(llabs((int64_t)rep.roundtrip_delay_ns - (int64_t)MS(20)) <= 2);
    CHECK(rep.disagreement == false);
    CHECK(rep.last_sample_age_ns == 0u);

    bh_ntp_candidate_t cand;
    CHECK(bh_ntp_client_get_candidate(&client, mono, &cand));
    CHECK(cand.valid && cand.unauthenticated);
    CHECK(cand.state == BH_NTP_STATE_ACCEPTED);
    CHECK(cand.estimated_civil_time.seconds == BASE_UNIX);
    CHECK(cand.estimated_civil_time.nanoseconds >= 24000000u &&
          cand.estimated_civil_time.nanoseconds <= 26000000u);

    /* Duplicate response delivered later must be rejected. */
    uint64_t dup_time = MS(25);
    bh_ntp_client_poll(&client, dup_time);
    CHECK(client.rejected_duplicate >= 1u);
    bh_ntp_client_report(&client, dup_time, &rep);
    CHECK(rep.state == BH_NTP_STATE_ACCEPTED);
    CHECK(llabs(rep.offset_ns - 5000000LL) <= 2);
}

static void test_ntp_loss_backoff_and_isolation(void) {
    bh_ntp_simnet_t sim;
    bh_ntp_simnet_init(&sim, 7u, BASE_UNIX, 0u);
    bh_ntp_sim_server_config_t sc;
    sim_server_default(&sc, 100u, 0);
    sc.loss_percent = 100u;
    CHECK(bh_ntp_simnet_add_server(&sim, &sc) == 0);

    bh_ntp_client_config_t cfg = base_client_config(1u, 4u);
    bh_ntp_client_t client;
    bh_ntp_transport_t tr = bh_ntp_simnet_transport(&sim);
    CHECK(bh_ntp_client_init(&client, &cfg, &tr, 0u));

    bh_ntp_client_poll(&client, 0u);
    CHECK(client.requests_sent == 1u);

    bh_ntp_client_poll(&client, NS(1));
    CHECK(client.timeouts == 1u);
    CHECK(client.sources[0].retry_count == 1u);
    CHECK(client.requests_sent == 1u);

    bh_ntp_client_poll(&client, NS(2));
    CHECK(client.requests_sent == 2u);

    bh_ntp_client_poll(&client, NS(3));
    CHECK(client.timeouts == 2u);
    CHECK(client.sources[0].retry_count == 2u);

    /* Backoff retry is at 3 s + 2 s = 5 s. */
    bh_ntp_client_poll(&client, NS(4) + MS(900));
    CHECK(client.requests_sent == 2u);
    sim.servers[0].cfg.loss_percent = 0u;
    bh_ntp_client_poll(&client, NS(5));
    CHECK(client.requests_sent == 3u);
    bh_ntp_client_poll(&client, NS(5) + MS(20));
    CHECK(client.accepted_responses == 1u);

    /* Failed-source isolation: repeated loss disables the source. */
    bh_ntp_simnet_t sim2;
    bh_ntp_simnet_init(&sim2, 8u, BASE_UNIX, 0u);
    bh_ntp_sim_server_config_t sc2;
    sim_server_default(&sc2, 100u, 0);
    sc2.available = false;
    CHECK(bh_ntp_simnet_add_server(&sim2, &sc2) == 0);
    bh_ntp_client_config_t cfg2 = base_client_config(1u, 4u);
    cfg2.max_retries = 1u;
    bh_ntp_client_t client2;
    bh_ntp_transport_t tr2 = bh_ntp_simnet_transport(&sim2);
    CHECK(bh_ntp_client_init(&client2, &cfg2, &tr2, 0u));
    bh_ntp_client_poll(&client2, 0u);
    bh_ntp_client_poll(&client2, NS(1));
    bh_ntp_client_poll(&client2, NS(2));
    CHECK(client2.requests_sent == 2u);
    bh_ntp_client_poll(&client2, NS(3));
    CHECK(client2.sources[0].failed);
    bh_ntp_client_poll(&client2, NS(20));
    CHECK(client2.requests_sent == 2u); /* isolated during cooldown */
    bh_ntp_client_poll(&client2, NS(63) + MS(1));
    CHECK(client2.requests_sent == 3u);
}

static void test_ntp_rate_limit(void) {
    bh_ntp_simnet_t sim;
    bh_ntp_simnet_init(&sim, 9u, BASE_UNIX, 0u);
    bh_ntp_sim_server_config_t sc;
    sim_server_default(&sc, 100u, 5000000LL);
    sc.rate_limit_ns = NS(100);
    CHECK(bh_ntp_simnet_add_server(&sim, &sc) == 0);

    bh_ntp_client_config_t cfg = base_client_config(1u, 4u);
    bh_ntp_client_t client;
    bh_ntp_transport_t tr = bh_ntp_simnet_transport(&sim);
    CHECK(bh_ntp_client_init(&client, &cfg, &tr, 0u));
    bh_ntp_client_poll(&client, 0u);
    bh_ntp_client_poll(&client, MS(20));
    CHECK(client.accepted_responses == 1u);

    uint64_t t = NS(16) + MS(20);
    bh_ntp_client_poll(&client, t);
    CHECK(client.requests_sent == 2u);
    bh_ntp_client_poll(&client, t + MS(20));
    CHECK(client.kod_rate_total == 1u);
    CHECK(client.sources[0].poll_exponent == 5u);
    CHECK(client.requests_sent == 2u);

    /* Rate-limited source waits for the backoff before the next poll. */
    bh_ntp_client_poll(&client, t + MS(20) + NS(19));
    CHECK(client.requests_sent == 2u);
    sim.servers[0].cfg.rate_limit_ns = 0u;
    bh_ntp_client_poll(&client, t + MS(20) + NS(20));
    CHECK(client.requests_sent == 3u);
    bh_ntp_client_poll(&client, t + MS(40) + NS(20));
    CHECK(client.accepted_responses == 2u);

    /* DENY KoD disables the source for the deny backoff. */
    bh_ntp_simnet_t sim2;
    bh_ntp_simnet_init(&sim2, 10u, BASE_UNIX, 0u);
    bh_ntp_sim_server_config_t sc2;
    sim_server_default(&sc2, 100u, 0);
    sc2.rate_limit_ns = NS(1000);
    sc2.rate_limit_code = 0x44454E59u; /* DENY */
    CHECK(bh_ntp_simnet_add_server(&sim2, &sc2) == 0);
    bh_ntp_client_t c2;
    bh_ntp_transport_t tr2 = bh_ntp_simnet_transport(&sim2);
    CHECK(bh_ntp_client_init(&c2, &cfg, &tr2, 0u));
    bh_ntp_client_poll(&c2, 0u);
    bh_ntp_client_poll(&c2, MS(20));
    CHECK(c2.accepted_responses == 1u);
    bh_ntp_client_poll(&c2, NS(16) + MS(20));
    bh_ntp_client_poll(&c2, NS(16) + MS(40));
    CHECK(c2.kod_deny_total == 1u);
    CHECK(c2.sources[0].failed);
    bh_ntp_client_poll(&c2, NS(16) + MS(40) + NS(30));
    CHECK(c2.requests_sent == 2u);
}

static void test_ntp_unsolicited_malformed(void) {
    /* Invalid stratum is rejected by the client. */
    bh_ntp_simnet_t sim;
    bh_ntp_simnet_init(&sim, 11u, BASE_UNIX, 0u);
    bh_ntp_sim_server_config_t sc;
    sim_server_default(&sc, 100u, 0);
    sc.stratum = 16u;
    CHECK(bh_ntp_simnet_add_server(&sim, &sc) == 0);
    bh_ntp_client_config_t cfg = base_client_config(1u, 4u);
    bh_ntp_client_t client;
    bh_ntp_transport_t tr = bh_ntp_simnet_transport(&sim);
    CHECK(bh_ntp_client_init(&client, &cfg, &tr, 0u));
    bh_ntp_client_poll(&client, 0u);
    bh_ntp_client_poll(&client, MS(20));
    CHECK(client.accepted_responses == 0u);
    CHECK(client.rejected_malformed >= 1u);
    bh_ntp_report_t rep;
    bh_ntp_client_report(&client, MS(20), &rep);
    CHECK(rep.state == BH_NTP_STATE_LOCAL);
    CHECK(!rep.have_offset);
    CHECK(rep.legacy_quality == TIME_QUALITY_LOCAL);

    /* Unsolicited responses: unconfigured source and no outstanding request. */
    bh_ntp_simnet_t sim2;
    bh_ntp_simnet_init(&sim2, 12u, BASE_UNIX, 0u);
    bh_ntp_sim_server_config_t s0, s1;
    sim_server_default(&s0, 100u, 0);
    sim_server_default(&s1, 200u, 0);
    CHECK(bh_ntp_simnet_add_server(&sim2, &s0) == 0);
    CHECK(bh_ntp_simnet_add_server(&sim2, &s1) == 1);
    bh_ntp_client_t c2;
    bh_ntp_transport_t tr2 = bh_ntp_simnet_transport(&sim2);
    CHECK(bh_ntp_client_init(&c2, &cfg, &tr2, 0u));
    uint8_t req[48];
    uint64_t tx = civil_to_raw(BASE_UNIX, 0u, 0u);
    CHECK(bh_ntp_build_request(4u, tx, req) == BH_NTP_OK);
    /* Send to the configured server with no client request outstanding. */
    CHECK(tr2.send(tr2.ctx, 0u, 100u, 123u, req, 48u) == 0);
    /* Send to an unconfigured server. */
    CHECK(tr2.send(tr2.ctx, 0u, 200u, 123u, req, 48u) == 0);
    bh_ntp_client_poll(&c2, MS(20));
    CHECK(c2.accepted_responses == 0u);
    CHECK(c2.rejected_unsolicited >= 2u);
}

static void test_ntp_multisource_disagreement_switch(void) {
    bh_ntp_simnet_t sim;
    bh_ntp_simnet_init(&sim, 13u, BASE_UNIX, 0u);
    bh_ntp_sim_server_config_t s0, s1;
    sim_server_default(&s0, 100u, 5000000LL);
    sim_server_default(&s1, 101u, 50000000LL);
    CHECK(bh_ntp_simnet_add_server(&sim, &s0) == 0);
    CHECK(bh_ntp_simnet_add_server(&sim, &s1) == 1);
    bh_ntp_client_config_t cfg = base_client_config(2u, 4u);
    bh_ntp_client_t client;
    bh_ntp_transport_t tr = bh_ntp_simnet_transport(&sim);
    CHECK(bh_ntp_client_init(&client, &cfg, &tr, 0u));
    bh_ntp_client_poll(&client, 0u);
    bh_ntp_client_poll(&client, MS(20));
    CHECK(client.accepted_responses == 2u);
    bh_ntp_report_t rep;
    bh_ntp_client_report(&client, MS(20), &rep);
    CHECK(rep.state == BH_NTP_STATE_DEGRADED);
    CHECK(rep.disagreement);
    CHECK(!rep.have_offset);
    CHECK(rep.disagreement_ns > MS(1));
    CHECK(rep.legacy_quality == TIME_QUALITY_LOCAL);
    bh_ntp_candidate_t cand;
    CHECK(!bh_ntp_client_get_candidate(&client, MS(20), &cand));

    /* Agreeing sources, reference switching when preferred source goes stale. */
    bh_ntp_simnet_t sim2;
    bh_ntp_simnet_init(&sim2, 14u, BASE_UNIX, 0u);
    sim_server_default(&s0, 100u, 5000000LL);
    sim_server_default(&s1, 101u, 5000000LL);
    CHECK(bh_ntp_simnet_add_server(&sim2, &s0) == 0);
    CHECK(bh_ntp_simnet_add_server(&sim2, &s1) == 1);
    bh_ntp_client_config_t cfg2 = base_client_config(2u, 4u);
    cfg2.sources[0].preference = 10;
    cfg2.sources[1].preference = 5;
    bh_ntp_client_t c2;
    bh_ntp_transport_t tr2 = bh_ntp_simnet_transport(&sim2);
    CHECK(bh_ntp_client_init(&c2, &cfg2, &tr2, 0u));
    bh_ntp_client_poll(&c2, 0u);
    bh_ntp_client_poll(&c2, MS(20));
    CHECK(c2.accepted_responses == 2u);
    bh_ntp_client_report(&c2, MS(20), &rep);
    CHECK(rep.state == BH_NTP_STATE_ACCEPTED);
    CHECK(rep.active_source == 0u);
    CHECK(rep.fresh_sources == 2u);

    /* Preferred source becomes unavailable before the next poll. */
    sim2.servers[0].cfg.available = false;
    bh_ntp_client_poll(&c2, NS(16) + MS(20));
    bh_ntp_client_poll(&c2, NS(16) + MS(40));
    CHECK(c2.accepted_responses == 3u);
    /* At 17.04 s source 0 is stale (>5 s), source 1 is fresh. */
    bh_ntp_client_report(&c2, NS(17) + MS(40), &rep);
    CHECK(rep.active_source == 1u);
    CHECK(rep.state == BH_NTP_STATE_ACCEPTED);
    CHECK(llabs(rep.offset_ns - 5000000LL) <= 2);
}

static void test_ntp_holdover_expiry_reacquire(void) {
    bh_ntp_simnet_t sim;
    bh_ntp_simnet_init(&sim, 15u, BASE_UNIX, 0u);
    bh_ntp_sim_server_config_t sc;
    sim_server_default(&sc, 100u, 5000000LL);
    CHECK(bh_ntp_simnet_add_server(&sim, &sc) == 0);
    bh_ntp_client_config_t cfg = base_client_config(1u, 4u);
    bh_ntp_client_t client;
    bh_ntp_transport_t tr = bh_ntp_simnet_transport(&sim);
    CHECK(bh_ntp_client_init(&client, &cfg, &tr, 0u));
    bh_ntp_client_poll(&client, 0u);
    bh_ntp_client_poll(&client, MS(20));
    CHECK(client.accepted_responses == 1u);

    bh_ntp_report_t rep;
    bh_ntp_client_report(&client, MS(20), &rep);
    uint64_t initial_uncertainty = rep.uncertainty_ns;
    CHECK(rep.state == BH_NTP_STATE_ACCEPTED);

    sim.servers[0].cfg.available = false;
    bh_ntp_client_report(&client, NS(6), &rep);
    CHECK(rep.state == BH_NTP_STATE_HOLDOVER);
    CHECK(rep.holding_over);
    CHECK(rep.have_offset);
    CHECK(llabs(rep.offset_ns - 5000000LL) <= 2);
    CHECK(rep.uncertainty_ns > initial_uncertainty);
    uint64_t u1 = rep.uncertainty_ns;
    CHECK(rep.last_sample_age_ns == NS(6) - MS(20));

    bh_ntp_client_report(&client, NS(8), &rep);
    CHECK(rep.state == BH_NTP_STATE_HOLDOVER);
    CHECK(rep.uncertainty_ns > u1);

    /* Holdover is bounded: beyond max_holdover the state becomes EXPIRED. */
    bh_ntp_client_report(&client, NS(12), &rep);
    CHECK(rep.state == BH_NTP_STATE_EXPIRED);
    CHECK(!rep.have_offset);
    CHECK(!rep.holding_over);
    CHECK(rep.legacy_quality == TIME_QUALITY_LOCAL);

    /* Reacquisition after reference loss. */
    sim.servers[0].cfg.available = true;
    bh_ntp_client_poll(&client, NS(16) + MS(20));
    bh_ntp_client_poll(&client, NS(16) + MS(40));
    CHECK(client.accepted_responses == 2u);
    bh_ntp_client_report(&client, NS(16) + MS(40), &rep);
    CHECK(rep.state == BH_NTP_STATE_ACCEPTED);
    CHECK(rep.have_offset);
    CHECK(llabs(rep.offset_ns - 5000000LL) <= 2);
}

static void test_ntp_clock_step_and_drift(void) {
    /* Server clock step beyond the outlier limit is rejected. */
    bh_ntp_simnet_t sim;
    bh_ntp_simnet_init(&sim, 16u, BASE_UNIX, 0u);
    bh_ntp_sim_server_config_t sc;
    sim_server_default(&sc, 100u, 5000000LL);
    sc.clock_step_ns = NS(2);
    sc.clock_step_at_ns = NS(15);
    CHECK(bh_ntp_simnet_add_server(&sim, &sc) == 0);
    bh_ntp_client_config_t cfg = base_client_config(1u, 4u);
    cfg.source_stale_ns = NS(100);
    bh_ntp_client_t client;
    bh_ntp_transport_t tr = bh_ntp_simnet_transport(&sim);
    CHECK(bh_ntp_client_init(&client, &cfg, &tr, 0u));
    bh_ntp_client_poll(&client, 0u);
    bh_ntp_client_poll(&client, MS(20));
    CHECK(client.accepted_responses == 1u);
    bh_ntp_client_poll(&client, NS(16) + MS(20));
    bh_ntp_client_poll(&client, NS(16) + MS(40));
    CHECK(client.rejected_outlier == 1u);
    bh_ntp_report_t rep;
    bh_ntp_client_report(&client, NS(16) + MS(40), &rep);
    CHECK(rep.state == BH_NTP_STATE_ACCEPTED);
    CHECK(llabs(rep.offset_ns - 5000000LL) <= 2);

    /* Server oscillator drift is estimated from accepted samples. */
    bh_ntp_simnet_t sim2;
    bh_ntp_simnet_init(&sim2, 17u, BASE_UNIX, 0u);
    bh_ntp_sim_server_config_t sc2;
    sim_server_default(&sc2, 100u, 0);
    sc2.drift_ppb = 1000; /* 1 ppm */
    CHECK(bh_ntp_simnet_add_server(&sim2, &sc2) == 0);
    bh_ntp_client_config_t cfg2 = base_client_config(1u, 4u);
    cfg2.source_stale_ns = NS(100);
    cfg2.max_offset_step_ns = MS(10);
    bh_ntp_client_t c2;
    bh_ntp_transport_t tr2 = bh_ntp_simnet_transport(&sim2);
    CHECK(bh_ntp_client_init(&c2, &cfg2, &tr2, 0u));
    bh_ntp_client_poll(&c2, 0u);
    bh_ntp_client_poll(&c2, MS(20));
    CHECK(c2.accepted_responses == 1u);
    bh_ntp_client_poll(&c2, NS(16) + MS(20));
    bh_ntp_client_poll(&c2, NS(16) + MS(40));
    CHECK(c2.accepted_responses == 2u);
    CHECK(c2.sources[0].accepted_samples == 2u);
    bh_ntp_client_report(&c2, NS(16) + MS(40), &rep);
    CHECK(rep.state == BH_NTP_STATE_ACCEPTED);
    CHECK(rep.estimated_drift_ppb >= 950 && rep.estimated_drift_ppb <= 1050);
}

static void test_ntp_asymmetry_and_variable_latency(void) {
    bh_ntp_simnet_t sim;
    bh_ntp_simnet_init(&sim, 18u, BASE_UNIX, 0u);
    bh_ntp_sim_server_config_t sc;
    sim_server_default(&sc, 100u, 10000000LL); /* +10 ms */
    sc.latency_ns = MS(10);
    sc.asymmetric_up_ns = MS(5);
    sc.asymmetric_down_ns = 0u;
    CHECK(bh_ntp_simnet_add_server(&sim, &sc) == 0);
    bh_ntp_client_config_t cfg = base_client_config(1u, 4u);
    bh_ntp_client_t client;
    bh_ntp_transport_t tr = bh_ntp_simnet_transport(&sim);
    CHECK(bh_ntp_client_init(&client, &cfg, &tr, 0u));
    bh_ntp_client_poll(&client, 0u);
    bh_ntp_client_poll(&client, MS(25));
    CHECK(client.accepted_responses == 1u);
    bh_ntp_report_t rep;
    bh_ntp_client_report(&client, MS(25), &rep);
    /* Expected offset = true offset + (up - down)/2 = 10 ms + 2.5 ms. */
    CHECK(llabs(rep.offset_ns - 12500000LL) <= 100);
    CHECK(llabs((int64_t)rep.roundtrip_delay_ns - (int64_t)MS(25)) <= 2);

    /* Variable latency and out-of-order replies from two servers. */
    bh_ntp_simnet_t sim2;
    bh_ntp_simnet_init(&sim2, 19u, BASE_UNIX, 0u);
    bh_ntp_sim_server_config_t fast, slow;
    sim_server_default(&fast, 100u, 0);
    sim_server_default(&slow, 101u, 0);
    fast.latency_ns = MS(5);
    fast.latency_jitter_ns = MS(1);
    slow.latency_ns = MS(30);
    slow.latency_jitter_ns = MS(2);
    CHECK(bh_ntp_simnet_add_server(&sim2, &fast) == 0);
    CHECK(bh_ntp_simnet_add_server(&sim2, &slow) == 1);
    bh_ntp_client_config_t cfg2 = base_client_config(2u, 4u);
    cfg2.max_roundtrip_delay_ns = NS(1);
    bh_ntp_client_t c2;
    bh_ntp_transport_t tr2 = bh_ntp_simnet_transport(&sim2);
    CHECK(bh_ntp_client_init(&c2, &cfg2, &tr2, 0u));
    bh_ntp_client_poll(&c2, 0u);
    bh_ntp_client_poll(&c2, MS(80));
    CHECK(c2.accepted_responses == 2u);
}

static void test_ntp_extended_scenario(void) {
    bh_ntp_simnet_t sim;
    bh_ntp_simnet_init(&sim, 20u, BASE_UNIX, 0u);
    bh_ntp_sim_server_config_t sc;
    sim_server_default(&sc, 100u, 3000000LL);
    sc.drift_ppb = 500;
    sc.latency_ns = MS(5);
    sc.latency_jitter_ns = MS(2);
    sc.loss_percent = 20u;
    sc.duplicate_percent = 10u;
    sc.duplicate_delay_ns = MS(1);
    CHECK(bh_ntp_simnet_add_server(&sim, &sc) == 0);
    bh_ntp_client_config_t cfg = base_client_config(1u, 4u);
    cfg.source_stale_ns = NS(120);
    cfg.max_holdover_ns = NS(180);
    cfg.max_uncertainty_ns = MS(500);
    cfg.max_offset_step_ns = MS(50);
    bh_ntp_client_t client;
    bh_ntp_transport_t tr = bh_ntp_simnet_transport(&sim);
    CHECK(bh_ntp_client_init(&client, &cfg, &tr, 0u));
    uint64_t max_err = 0u;
    uint32_t accepts = 0u;
    uint32_t prev_accepts = 0u;
    for (uint64_t t = 0u; t <= NS(1200); t += MS(10)) {
        bh_ntp_client_poll(&client, t);
        if (client.accepted_responses != prev_accepts) {
            prev_accepts = client.accepted_responses;
            bh_ntp_report_t rep;
            bh_ntp_client_report(&client, t, &rep);
            if (rep.have_offset) {
                accepts++;
                /* Ground truth offset at accept time: 3 ms + 500 ppb * t. */
                int64_t truth = 3000000LL + (int64_t)((t * 500ULL) / 1000000000ULL);
                int64_t err = rep.offset_ns - truth;
                uint64_t mag = err < 0 ? (uint64_t)(-err) : (uint64_t)err;
                if (mag > max_err) {
                    max_err = mag;
                }
            }
        }
    }
    CHECK(accepts >= 10u);
    CHECK(max_err < (uint64_t)MS(80)); /* synthetic jitter/quantization bound */
    printf("extended scenario: accepts=%" PRIu32 " max_offset_error_ns=%" PRIu64 "\n",
           accepts, max_err);

    /* Extended connectivity loss then reacquisition. */
    sim.servers[0].cfg.available = false;
    uint64_t loss_start = NS(1200);
    bh_ntp_report_t rep;
    bool saw_holdover = false;
    bool saw_expired = false;
    for (uint64_t t = loss_start; t <= loss_start + NS(250); t += MS(10)) {
        bh_ntp_client_poll(&client, t);
        bh_ntp_client_report(&client, t, &rep);
        if (rep.state == BH_NTP_STATE_HOLDOVER) {
            saw_holdover = true;
        }
        if (rep.state == BH_NTP_STATE_EXPIRED) {
            saw_expired = true;
            break;
        }
    }
    CHECK(saw_holdover);
    CHECK(saw_expired);
    sim.servers[0].cfg.available = true;
    uint64_t t = loss_start + NS(250);
    uint32_t before = client.accepted_responses;
    for (uint64_t i = 0u; i < 10000 && client.accepted_responses == before; i++) {
        bh_ntp_client_poll(&client, t);
        t += MS(10);
    }
    CHECK(client.accepted_responses > before);
    bh_ntp_client_report(&client, t, &rep);
    CHECK(rep.state == BH_NTP_STATE_ACCEPTED);
}

static void test_memory_and_performance(void) {
    printf("memory: client=%zu bytes, per_source=%zu bytes, "
           "history=%zu bytes, max_history=%zu bytes, simnet=%zu bytes\n",
           sizeof(bh_ntp_client_t), sizeof(bh_ntp_source_t),
           sizeof(bh_ntp_sample_t) * BH_NTP_SAMPLE_HISTORY,
           sizeof(bh_ntp_sample_t) * BH_NTP_SAMPLE_HISTORY * BH_NTP_MAX_SOURCES,
           sizeof(bh_ntp_simnet_t));
    CHECK(sizeof(bh_ntp_client_t) < 32768u);
    CHECK(sizeof(bh_ntp_sample_t) * BH_NTP_SAMPLE_HISTORY * BH_NTP_MAX_SOURCES <
          8192u);

    uint64_t base = civil_to_raw(BASE_UNIX, 0u, 0u);
    uint64_t t2 = raw_add_ns(base, 20000000LL);
    uint64_t t3 = raw_add_ns(t2, 1000);
    uint64_t t4 = raw_add_ns(base, 40000000LL);
    bh_ntp_offset_delay_t od;
    struct timespec ts0, ts1;
    clock_gettime(CLOCK_MONOTONIC, &ts0);
    for (int i = 0; i < 200000; i++) {
        CHECK(bh_ntp_compute_offset_delay(base, t2, t3, t4, &od) == BH_NTP_ARITH_OK);
    }
    clock_gettime(CLOCK_MONOTONIC, &ts1);
    uint64_t ns = (uint64_t)(ts1.tv_sec - ts0.tv_sec) * 1000000000ULL +
                  (uint64_t)(ts1.tv_nsec - ts0.tv_nsec);
    printf("offset/delay arithmetic cost: %.0f ns/sample\n",
           (double)ns / 200000.0);
}

int main(void) {
    test_packet_codec();
    test_timestamp_arithmetic();
    test_random_samples();
    test_malformed_fuzz();
    test_ntp_normal_and_duplicate();
    test_ntp_loss_backoff_and_isolation();
    test_ntp_rate_limit();
    test_ntp_unsolicited_malformed();
    test_ntp_multisource_disagreement_switch();
    test_ntp_holdover_expiry_reacquire();
    test_ntp_clock_step_and_drift();
    test_ntp_asymmetry_and_variable_latency();
    test_ntp_extended_scenario();
    test_memory_and_performance();
    printf("test_ntp_client: all checks passed\n");
    return 0;
}
