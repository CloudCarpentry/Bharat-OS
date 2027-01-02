#pragma once
/*
 * BH-TIME-003A: bounded IEEE 1588 PTPv2 end-to-end initial profile codec.
 *
 * Supported message types are Sync, Follow_Up, Delay_Req, Delay_Resp and
 * Announce.  This codec does not implement PTP port state, BMCA, transparent
 * clocks, Pdelay or one-step/peer-delay operation.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BH_PTP_HEADER_SIZE 34u
#define BH_PTP_SYNC_SIZE 44u
#define BH_PTP_FOLLOW_UP_SIZE 44u
#define BH_PTP_DELAY_REQ_SIZE 44u
#define BH_PTP_DELAY_RESP_SIZE 54u
#define BH_PTP_ANNOUNCE_SIZE 64u
#define BH_PTP_VERSION_2 2u

typedef enum {
    BH_PTP_MSG_SYNC = 0,
    BH_PTP_MSG_DELAY_REQ = 1,
    BH_PTP_MSG_PDELAY_REQ = 2,
    BH_PTP_MSG_PDELAY_RESP = 3,
    BH_PTP_MSG_FOLLOW_UP = 8,
    BH_PTP_MSG_DELAY_RESP = 9,
    BH_PTP_MSG_PDELAY_RESP_FOLLOW_UP = 10,
    BH_PTP_MSG_ANNOUNCE = 11,
    BH_PTP_MSG_SIGNALING = 12,
    BH_PTP_MSG_MANAGEMENT = 13
} bh_ptp_message_type_t;

typedef struct {
    uint64_t seconds;
    uint32_t nanoseconds;
} bh_ptp_timestamp_t;

typedef struct {
    uint8_t clock_identity[8];
    uint16_t port_identity;
} bh_ptp_port_identity_t;

typedef struct {
    uint8_t type;
    uint8_t version;
    uint16_t message_length;
    uint8_t domain;
    uint8_t transport_specific;
    uint16_t sequence_id;
    uint16_t flags;
    int64_t correction_raw;
    bh_ptp_port_identity_t source;
    uint8_t control;
    bh_ptp_timestamp_t origin_timestamp;
    bh_ptp_timestamp_t precise_origin_timestamp;
    bh_ptp_timestamp_t receive_timestamp;
    bh_ptp_port_identity_t requesting_port;
    int16_t utc_offset;
    uint8_t grandmaster_priority1;
    uint8_t grandmaster_priority2;
    uint8_t grandmaster_class;
    uint8_t grandmaster_accuracy;
    uint16_t grandmaster_variance;
    uint8_t grandmaster_identity[8];
    uint16_t steps_removed;
    uint8_t time_source;
} bh_ptp_packet_t;

typedef enum {
    BH_PTP_PARSE_OK = 0,
    BH_PTP_ERR_NULL,
    BH_PTP_ERR_TOO_SHORT,
    BH_PTP_ERR_LENGTH,
    BH_PTP_ERR_TYPE,
    BH_PTP_ERR_VERSION,
    BH_PTP_ERR_DOMAIN,
    BH_PTP_ERR_TIMESTAMP,
    BH_PTP_ERR_SEQUENCE,
    BH_PTP_ERR_SOURCE,
    BH_PTP_ERR_FIELD,
    BH_PTP_ERR_PROFILE,
    BH_PTP_ERR_CORRECTION
} bh_ptp_status_t;

bh_ptp_status_t bh_ptp_parse_packet(const uint8_t *buf, size_t len,
                                    uint8_t configured_domain,
                                    bh_ptp_packet_t *out);
bh_ptp_status_t bh_ptp_build_delay_req(uint8_t domain,
                                       const bh_ptp_port_identity_t *source,
                                       uint16_t sequence_id,
                                       const bh_ptp_timestamp_t *origin,
                                       int64_t correction_raw,
                                       uint8_t out[BH_PTP_DELAY_REQ_SIZE]);
