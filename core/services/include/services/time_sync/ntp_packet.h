#pragma once
/*
 * BH-TIME-002A: isolated RFC 5905 NTPv4 client packet codec.
 *
 * This module is protocol logic only. It carries no clock authority and
 * does not modify any kernel, scheduler or UAPI state.
 */
#include <stddef.h>
#include <stdint.h>

#define BH_NTP_PACKET_SIZE 48u
#define BH_NTP_VERSION 4u
#define BH_NTP_MODE_CLIENT 3u
#define BH_NTP_MODE_SERVER 4u

typedef struct {
    uint8_t li;
    uint8_t version;
    uint8_t mode;
    uint8_t stratum;
    int8_t poll;
    int8_t precision;
    int32_t root_delay_raw;      /* signed 16.16 fixed point */
    uint32_t root_dispersion_raw;/* unsigned 16.16 fixed point */
    uint32_t reference_id;       /* network order bytes as host uint32 */
    uint64_t reference_ts;       /* NTP 64-bit timestamp */
    uint64_t originate_ts;
    uint64_t receive_ts;
    uint64_t transmit_ts;
} bh_ntp_packet_t;

typedef enum {
    BH_NTP_OK = 0,
    BH_NTP_ERR_NULL,
    BH_NTP_ERR_TOO_SHORT,
    BH_NTP_ERR_UNSUPPORTED_EXTENSION,
    BH_NTP_ERR_VERSION,
    BH_NTP_ERR_MODE,
    BH_NTP_ERR_LI_UNSYNC,
    BH_NTP_ERR_STRATUM,
    BH_NTP_ERR_KOD,
    BH_NTP_ERR_KOD_UNSUPPORTED,
    BH_NTP_ERR_TIMESTAMP,
    BH_NTP_ERR_ROOT_DELAY,
    BH_NTP_ERR_FIELD
} bh_ntp_status_t;

typedef enum {
    BH_NTP_KOD_NONE = 0,
    BH_NTP_KOD_RATE,
    BH_NTP_KOD_DENY,
    BH_NTP_KOD_RSTR,
    BH_NTP_KOD_OTHER
} bh_ntp_kod_t;

typedef struct {
    bh_ntp_packet_t hdr;
    bh_ntp_kod_t kod;
} bh_ntp_response_t;

/* Build a 48-byte client request. The transmit timestamp is the request cookie. */
bh_ntp_status_t bh_ntp_build_request(uint8_t poll, uint64_t transmit_ts,
                                     uint8_t out[BH_NTP_PACKET_SIZE]);

/*
 * Parse and validate a server response. Exactly 48 bytes are accepted.
 * Longer packets are rejected as unsupported extension/authentication formats.
 * A supported Kiss-o'-Death packet returns BH_NTP_ERR_KOD and fills out->kod.
 */
bh_ntp_status_t bh_ntp_parse_response(const uint8_t *buf, size_t len,
                                      bh_ntp_response_t *out);
