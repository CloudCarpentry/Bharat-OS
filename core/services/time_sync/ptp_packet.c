#include "services/time_sync/ptp_packet.h"
#include <limits.h>
#include <string.h>

#define PTP_SEC_MAX UINT64_C(0x0000FFFFFFFFFFFF)
#define PTP_CORRECTION_MAX UINT64_C(0x7FFFFFFFFFFFFFFF)

static uint16_t get16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t get32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static uint64_t get48(const uint8_t *p) {
    return ((uint64_t)p[0] << 40) | ((uint64_t)p[1] << 32) |
           ((uint64_t)p[2] << 24) | ((uint64_t)p[3] << 16) |
           ((uint64_t)p[4] << 8) | p[5];
}

static int64_t get64_signed(const uint8_t *p) {
    uint64_t u = 0u;
    for (uint32_t i = 0u; i < 8u; ++i) u = (u << 8) | p[i];
    if (u <= (uint64_t)INT64_MAX) return (int64_t)u;
    return -1 - (int64_t)(~u);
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

static bh_ptp_status_t parse_ptp_timestamp(const uint8_t *p,
                                           bh_ptp_timestamp_t *out) {
    uint64_t sec = get48(p);
    uint32_t nsec = get32(p + 6);
    if (sec > PTP_SEC_MAX || nsec >= 1000000000u) return BH_PTP_ERR_TIMESTAMP;
    out->seconds = sec;
    out->nanoseconds = nsec;
    return BH_PTP_PARSE_OK;
}

static bool valid_source(const bh_ptp_port_identity_t *s) {
    if (!s) return false;
    for (uint32_t i = 0u; i < 8u; ++i) if (s->clock_identity[i] != 0u) return true;
    return false;
}

bh_ptp_status_t bh_ptp_parse_packet(const uint8_t *buf, size_t len,
                                    uint8_t configured_domain,
                                    bh_ptp_packet_t *out) {
    if (!buf || !out) return BH_PTP_ERR_NULL;
    if (len < BH_PTP_HEADER_SIZE) return BH_PTP_ERR_TOO_SHORT;
    memset(out, 0, sizeof(*out));

    out->transport_specific = buf[0] >> 4;
    out->type = buf[0] & 0x0fu;
    out->version = buf[1] & 0xfu;
    if (out->version != BH_PTP_VERSION_2) return BH_PTP_ERR_VERSION;
    out->message_length = get16(buf + 2);
    out->domain = buf[4];
    out->flags = get16(buf + 6);
    out->correction_raw = get64_signed(buf + 8);
    memcpy(out->source.clock_identity, buf + 20, 8);
    out->source.port_identity = get16(buf + 28);
    out->sequence_id = get16(buf + 30);
    out->control = buf[32];

    if (out->domain != configured_domain) return BH_PTP_ERR_DOMAIN;
    if (out->sequence_id == 0xffffu) {
        /* Rollover is handled explicitly by the correlation engine; zero is valid. */
    }
    if (!valid_source(&out->source)) return BH_PTP_ERR_SOURCE;
    uint64_t correction_abs;
    if (out->correction_raw >= 0)
        correction_abs = (uint64_t)out->correction_raw;
    else
        correction_abs = (uint64_t)(-(out->correction_raw + 1)) + 1u;
    if (correction_abs > PTP_CORRECTION_MAX)
        return BH_PTP_ERR_CORRECTION;

    switch (out->type) {
    case BH_PTP_MSG_SYNC:
    case BH_PTP_MSG_DELAY_REQ:
        if (len != BH_PTP_SYNC_SIZE || out->message_length != BH_PTP_SYNC_SIZE)
            return BH_PTP_ERR_LENGTH;
        if (parse_ptp_timestamp(buf + 34, &out->origin_timestamp) != BH_PTP_PARSE_OK)
            return BH_PTP_ERR_TIMESTAMP;
        break;
    case BH_PTP_MSG_FOLLOW_UP:
        if (len != BH_PTP_FOLLOW_UP_SIZE || out->message_length != BH_PTP_FOLLOW_UP_SIZE)
            return BH_PTP_ERR_LENGTH;
        if (parse_ptp_timestamp(buf + 34, &out->precise_origin_timestamp) != BH_PTP_PARSE_OK)
            return BH_PTP_ERR_TIMESTAMP;
        break;
    case BH_PTP_MSG_DELAY_RESP:
        if (len != BH_PTP_DELAY_RESP_SIZE || out->message_length != BH_PTP_DELAY_RESP_SIZE)
            return BH_PTP_ERR_LENGTH;
        if (parse_ptp_timestamp(buf + 34, &out->receive_timestamp) != BH_PTP_PARSE_OK)
            return BH_PTP_ERR_TIMESTAMP;
        memcpy(out->requesting_port.clock_identity, buf + 44, 8);
        out->requesting_port.port_identity = get16(buf + 52);
        if (!valid_source(&out->requesting_port)) return BH_PTP_ERR_SOURCE;
        break;
    case BH_PTP_MSG_ANNOUNCE:
        if (len != BH_PTP_ANNOUNCE_SIZE || out->message_length != BH_PTP_ANNOUNCE_SIZE)
            return BH_PTP_ERR_PROFILE;
        if (parse_ptp_timestamp(buf + 34, &out->origin_timestamp) != BH_PTP_PARSE_OK)
            return BH_PTP_ERR_TIMESTAMP;
        out->utc_offset = (int16_t)get16(buf + 44);
        out->grandmaster_priority1 = buf[47];
        out->grandmaster_priority2 = buf[52];
        out->grandmaster_class = buf[48];
        out->grandmaster_accuracy = buf[49];
        out->grandmaster_variance = get16(buf + 50);
        memcpy(out->grandmaster_identity, buf + 53, 8);
        out->steps_removed = get16(buf + 61);
        out->time_source = buf[63];
        break;
    default:
        return BH_PTP_ERR_TYPE;
    }
    return BH_PTP_PARSE_OK;
}

bh_ptp_status_t bh_ptp_build_delay_req(uint8_t domain,
                                       const bh_ptp_port_identity_t *source,
                                       uint16_t sequence_id,
                                       const bh_ptp_timestamp_t *origin,
                                       int64_t correction_raw,
                                       uint8_t out[BH_PTP_DELAY_REQ_SIZE]) {
    if (!source || !origin || !out) return BH_PTP_ERR_NULL;
    if (origin->seconds > PTP_SEC_MAX || origin->nanoseconds >= 1000000000u)
        return BH_PTP_ERR_TIMESTAMP;
    if (!valid_source(source)) return BH_PTP_ERR_SOURCE;
    memset(out, 0, BH_PTP_DELAY_REQ_SIZE);
    out[0] = BH_PTP_MSG_DELAY_REQ;
    out[1] = BH_PTP_VERSION_2;
    put16(out + 2, BH_PTP_DELAY_REQ_SIZE);
    out[4] = domain;
    put64(out + 8, correction_raw);
    memcpy(out + 20, source->clock_identity, 8);
    put16(out + 28, source->port_identity);
    put16(out + 30, sequence_id);
    out[32] = 0x06;
    put48(out + 34, origin->seconds);
    put32(out + 40, origin->nanoseconds);
    return BH_PTP_PARSE_OK;
}
