#include "services/time_sync/ntp_packet.h"

static uint32_t read_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint64_t read_be64(const uint8_t *p) {
    return ((uint64_t)read_be32(p) << 32) | (uint64_t)read_be32(p + 4);
}

static void write_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void write_be64(uint8_t *p, uint64_t v) {
    write_be32(p, (uint32_t)(v >> 32));
    write_be32(p + 4, (uint32_t)v);
}

bh_ntp_status_t bh_ntp_build_request(uint8_t poll, uint64_t transmit_ts,
                                     uint8_t out[BH_NTP_PACKET_SIZE]) {
    if (!out) {
        return BH_NTP_ERR_NULL;
    }
    if (poll > 17u) {
        return BH_NTP_ERR_FIELD;
    }
    if (transmit_ts == 0u) {
        return BH_NTP_ERR_TIMESTAMP;
    }

    for (size_t i = 0; i < BH_NTP_PACKET_SIZE; i++) {
        out[i] = 0u;
    }
    /* LI = 0 (no warning), VN = 4, Mode = 3 (client). */
    out[0] = (uint8_t)((BH_NTP_VERSION << 3) | BH_NTP_MODE_CLIENT);
    out[1] = 0u;      /* stratum 0 for client request */
    out[2] = poll;
    out[3] = 0u;      /* precision */
    write_be64(out + 40, transmit_ts);
    return BH_NTP_OK;
}

static bh_ntp_kod_t classify_kod(uint32_t refid, int *supported) {
    *supported = 0;
    switch (refid) {
        case 0x52415445u: /* "RATE" */
            *supported = 1;
            return BH_NTP_KOD_RATE;
        case 0x44454E59u: /* "DENY" */
            *supported = 1;
            return BH_NTP_KOD_DENY;
        case 0x52535452u: /* "RSTR" */
            *supported = 1;
            return BH_NTP_KOD_RSTR;
        default:
            return BH_NTP_KOD_OTHER;
    }
}

bh_ntp_status_t bh_ntp_parse_response(const uint8_t *buf, size_t len,
                                      bh_ntp_response_t *out) {
    if (!buf || !out) {
        return BH_NTP_ERR_NULL;
    }
    out->kod = BH_NTP_KOD_NONE;
    if (len < BH_NTP_PACKET_SIZE) {
        return BH_NTP_ERR_TOO_SHORT;
    }
    if (len > BH_NTP_PACKET_SIZE) {
        /* Extension fields and MAC/authentication formats are not supported. */
        return BH_NTP_ERR_UNSUPPORTED_EXTENSION;
    }

    uint8_t b0 = buf[0];
    uint8_t version = (uint8_t)((b0 >> 3) & 0x07u);
    uint8_t mode = (uint8_t)(b0 & 0x07u);
    uint8_t li = (uint8_t)((b0 >> 6) & 0x03u);

    if (version != BH_NTP_VERSION) {
        return BH_NTP_ERR_VERSION;
    }
    if (mode != BH_NTP_MODE_SERVER) {
        return BH_NTP_ERR_MODE;
    }
    if (li == 3u) {
        return BH_NTP_ERR_LI_UNSYNC;
    }

    uint8_t stratum = buf[1];
    int8_t poll = (int8_t)buf[2];
    int8_t precision = (int8_t)buf[3];
    int32_t root_delay = (int32_t)read_be32(buf + 4);
    uint32_t root_disp = read_be32(buf + 8);
    uint32_t refid = read_be32(buf + 12);
    uint64_t ref_ts = read_be64(buf + 16);
    uint64_t orig_ts = read_be64(buf + 24);
    uint64_t recv_ts = read_be64(buf + 32);
    uint64_t xmit_ts = read_be64(buf + 40);

    out->hdr.li = li;
    out->hdr.version = version;
    out->hdr.mode = mode;
    out->hdr.stratum = stratum;
    out->hdr.poll = poll;
    out->hdr.precision = precision;
    out->hdr.root_delay_raw = root_delay;
    out->hdr.root_dispersion_raw = root_disp;
    out->hdr.reference_id = refid;
    out->hdr.reference_ts = ref_ts;
    out->hdr.originate_ts = orig_ts;
    out->hdr.receive_ts = recv_ts;
    out->hdr.transmit_ts = xmit_ts;

    if (stratum == 0u) {
        int supported = 0;
        bh_ntp_kod_t kod = classify_kod(refid, &supported);
        out->kod = kod;
        if (supported) {
            return BH_NTP_ERR_KOD;
        }
        return BH_NTP_ERR_KOD_UNSUPPORTED;
    }
    if (stratum >= 16u) {
        return BH_NTP_ERR_STRATUM;
    }
    if (poll < -6 || poll > 17) {
        return BH_NTP_ERR_FIELD;
    }
    if (precision < -32 || precision > 32) {
        return BH_NTP_ERR_FIELD;
    }
    if (root_delay < 0) {
        return BH_NTP_ERR_ROOT_DELAY;
    }
    if (ref_ts == 0u || orig_ts == 0u || recv_ts == 0u || xmit_ts == 0u) {
        return BH_NTP_ERR_TIMESTAMP;
    }
    if (recv_ts > xmit_ts) {
        return BH_NTP_ERR_TIMESTAMP;
    }
    if (ref_ts > recv_ts) {
        return BH_NTP_ERR_TIMESTAMP;
    }
    return BH_NTP_OK;
}
