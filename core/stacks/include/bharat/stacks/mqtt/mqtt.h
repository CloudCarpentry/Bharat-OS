#ifndef BHARAT_STACKS_MQTT_H
#define BHARAT_STACKS_MQTT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Portable MQTT 3.1.1 protocol subset (BH-IND-003A, extended by BH-IND-003B and
 * BH-IND-003C).
 *
 * This library is freestanding C11: no POSIX, no dynamic allocation, no
 * global mutable state. Callers own all buffers and stream state.
 *
 * Supported subset:
 * - Fixed header parsing and Remaining Length encoding/decoding.
 * - CONNECT encoding (clean session only, no will/username/password).
 * - CONNACK decoding.
 * - QoS 0/1 PUBLISH encoding and decoding, client-side PUBACK encoding.
 * - SUBSCRIBE/SUBSCRIBE encoding and SUBACK decoding, topic-filter validation.
 * - UNSUBSCRIBE encoding and UNSUBACK decoding.
 * - PINGREQ encoding, PINGRESP decoding, DISCONNECT encoding.
 * - Bounded, transport-independent byte-stream assembly (server and client
 *   modes).
 *
 * The client state machine (CONNECT/CONNACK, QoS 0/1, subscriptions, incoming
 * message dispatch, keepalive, reconnect and pending QoS 1 tracking) is
 * declared in mqtt_client.h.
 *
 * Unsupported features fail explicitly: QoS 2, persistent sessions, will,
 * username/password, TLS, MQTT 5. */

#define BH_MQTT_PROTOCOL_NAME          "MQTT"
#define BH_MQTT_PROTOCOL_NAME_LEN      4u
#define BH_MQTT_PROTOCOL_LEVEL         4u
#define BH_MQTT_MAX_REMAINING_LENGTH   268435455u /* 0x0FFFFFFF */
#define BH_MQTT_MAX_PACKET_SIZE        (BH_MQTT_MAX_REMAINING_LENGTH + 5u)
#define BH_MQTT_MAX_STRING_LEN         65535u
#define BH_MQTT_CLIENT_ID_MAX_LEN      23u
#define BH_MQTT_STREAM_MIN_CAPACITY    5u
#define BH_MQTT_PACKET_ID_MIN          1u
#define BH_MQTT_PACKET_ID_MAX          65535u

/* CONNACK return codes (MQTT 3.1.1 section 3.2.2.3). */
#define BH_MQTT_CONNACK_ACCEPTED                   0u
#define BH_MQTT_CONNACK_UNACCEPTABLE_PROTOCOL      1u
#define BH_MQTT_CONNACK_IDENTIFIER_REJECTED        2u
#define BH_MQTT_CONNACK_SERVER_UNAVAILABLE         3u
#define BH_MQTT_CONNACK_BAD_USER_OR_PASSWORD       4u
#define BH_MQTT_CONNACK_NOT_AUTHORIZED             5u

typedef enum {
    BH_MQTT_OK = 0,
    BH_MQTT_NEED_MORE = 1, /* stream/fixed header: not enough bytes yet */

    BH_MQTT_ERR_INVALID_ARG = -1,
    BH_MQTT_ERR_BUFFER_TOO_SMALL = -2,
    BH_MQTT_ERR_BAD_FRAME = -3,             /* invalid type/flags/content */
    BH_MQTT_ERR_BAD_REMAINING_LENGTH = -4,  /* malformed Remaining Length */
    BH_MQTT_ERR_PACKET_TOO_LARGE = -5,      /* exceeds configured maximum */
    BH_MQTT_ERR_TRUNCATED = -6,             /* packet ends before declared */
    BH_MQTT_ERR_BAD_UTF8 = -7,              /* ill-formed UTF-8 string */
    BH_MQTT_ERR_INVALID_TOPIC = -8,         /* empty, oversized or wildcard */
    BH_MQTT_ERR_INVALID_CLIENT_ID = -9,
    BH_MQTT_ERR_UNSUPPORTED_PACKET = -10,
    BH_MQTT_ERR_UNSUPPORTED_QOS = -11,
    BH_MQTT_ERR_UNSUPPORTED_FEATURE = -12,  /* persistent session, will, auth */
    BH_MQTT_ERR_STREAM_FAULT = -13,         /* stream latched; call reset */
    BH_MQTT_ERR_OVERFLOW = -14,             /* length exceeds protocol max */
    BH_MQTT_ERR_EXHAUSTED = -15,            /* pending QoS 1 slot table full */
    BH_MQTT_ERR_UNEXPECTED_PUBACK = -16,    /* duplicate, unknown or stray PUBACK */
    BH_MQTT_ERR_CONNACK_REJECTED = -17,     /* server refused the connection */
    BH_MQTT_ERR_TIMEOUT = -18,              /* connect or PINGRESP deadline expired */
    BH_MQTT_ERR_TRANSPORT = -19,            /* transport closed or failed */
    BH_MQTT_ERR_INVALID_STATE = -20,        /* operation not allowed in this state */
    BH_MQTT_ERR_UNEXPECTED_PACKET = -21,    /* packet not expected in this state */
    BH_MQTT_ERR_NOT_FOUND = -22,            /* packet id is not tracked */
    BH_MQTT_ERR_UNEXPECTED_SUBACK = -23,    /* duplicate, unknown or stray SUBACK */
    BH_MQTT_ERR_UNEXPECTED_UNSUBACK = -24   /* duplicate, unknown or stray UNSUBACK */
} bh_mqtt_status_t;

typedef enum {
    BH_MQTT_PACKET_CONNECT = 1,
    BH_MQTT_PACKET_CONNACK = 2,
    BH_MQTT_PACKET_PUBLISH = 3,
    BH_MQTT_PACKET_PUBACK = 4,
    BH_MQTT_PACKET_PUBREC = 5,
    BH_MQTT_PACKET_PUBREL = 6,
    BH_MQTT_PACKET_PUBCOMP = 7,
    BH_MQTT_PACKET_SUBSCRIBE = 8,
    BH_MQTT_PACKET_SUBACK = 9,
    BH_MQTT_PACKET_UNSUBSCRIBE = 10,
    BH_MQTT_PACKET_UNSUBACK = 11,
    BH_MQTT_PACKET_PINGREQ = 12,
    BH_MQTT_PACKET_PINGRESP = 13,
    BH_MQTT_PACKET_DISCONNECT = 14
} bh_mqtt_packet_type_t;

typedef struct {
    bh_mqtt_packet_type_t type;
    uint8_t flags;            /* low nibble of fixed header byte 1 */
    bool dup;
    uint8_t qos;              /* 0, 1 or 2 (3 is rejected as malformed) */
    bool retain;
    uint32_t remaining_length;
    size_t header_len;        /* 1 + Remaining Length field bytes */
} bh_mqtt_fixed_header_t;

typedef struct {
    const char *client_id;    /* 1..23 ASCII [0-9A-Za-z] bytes */
    size_t client_id_len;
    uint16_t keep_alive_s;
    bool clean_session;       /* must be true in this subset */
} bh_mqtt_connect_t;

typedef struct {
    bool session_present;
    uint8_t return_code;      /* 0..5 */
} bh_mqtt_connack_t;

typedef struct {
    const char *topic;        /* UTF-8, no wildcards */
    size_t topic_len;
    const uint8_t *payload;   /* arbitrary bytes; may contain 0x00 */
    size_t payload_len;
    bool retain;
} bh_mqtt_publish_t;

/* Decoded incoming QoS 0 or QoS 1 PUBLISH view (server to client). The topic
 * and payload point into the input packet buffer and are not copied. */
typedef struct {
    const char *topic;
    size_t topic_len;
    const uint8_t *payload;
    size_t payload_len;
    uint8_t qos;             /* 0 or 1 */
    bool dup;
    bool retain;
    uint16_t packet_id;      /* 0 for QoS 0 */
} bh_mqtt_incoming_publish_t;

/* Raw packet view returned by the stream assembler. Pointers point into the
 * caller-owned stream buffer and stay valid until the next stream call. */
typedef struct {
    bh_mqtt_packet_type_t type;
    uint8_t flags;
    bool dup;
    bool retain;
    uint8_t qos;
    uint32_t remaining_length;
    const uint8_t *data;
    size_t len;
    size_t header_len;
} bh_mqtt_stream_packet_t;

/* Bounded byte-stream assembler state. Storage is caller-owned (init takes a
 * buffer of buffer_cap bytes). max_packet_size is the largest accepted total
 * packet size (fixed header + Remaining Length body) and must be at least
 * BH_MQTT_STREAM_MIN_CAPACITY and at most buffer_cap. */
/* Stream protocol mode.
 * BH_MQTT_STREAM_MODE_SERVER keeps the BH-IND-003A subset (CONNECT, CONNACK,
 * QoS 0 PUBLISH, PINGREQ, PINGRESP, DISCONNECT).
 * BH_MQTT_STREAM_MODE_CLIENT accepts server responses needed by the client
 * state machine: CONNACK, PUBACK, SUBACK, UNSUBACK, PINGRESP and incoming QoS
 * 0/1 PUBLISH. */
typedef enum {
    BH_MQTT_STREAM_MODE_SERVER = 0,
    BH_MQTT_STREAM_MODE_CLIENT = 1
} bh_mqtt_stream_mode_t;

typedef struct {
    uint8_t *buffer;
    size_t buffer_cap;
    size_t max_packet_size;
    size_t head;
    size_t tail;
    uint64_t packets_parsed;
    uint64_t packets_rejected;
    uint64_t bytes_consumed;
    bh_mqtt_status_t fault;
    uint8_t mode; /* bh_mqtt_stream_mode_t */
} bh_mqtt_stream_t;

/* Remaining Length field (MQTT 3.1.1 section 2.2.3), 1..4 bytes.
 * encode: out[4] must hold up to 4 bytes; returns BH_MQTT_ERR_OVERFLOW when
 * value > BH_MQTT_MAX_REMAINING_LENGTH.
 * decode: returns BH_MQTT_NEED_MORE if the field is not complete yet,
 * BH_MQTT_ERR_BAD_REMAINING_LENGTH for more than 4 bytes or a non-minimal
 * encoding (for example 0x80 0x00). */
bh_mqtt_status_t bh_mqtt_remaining_length_encode(uint32_t value,
                                                  uint8_t out[4],
                                                  size_t *out_len);
bh_mqtt_status_t bh_mqtt_remaining_length_decode(const uint8_t *data,
                                                  size_t len,
                                                  uint32_t *out_value,
                                                  size_t *out_bytes);

/* Parse the fixed header from the start of a packet buffer. Returns
 * BH_MQTT_NEED_MORE until the Remaining Length field is complete. Invalid
 * packet types, reserved flag bits, DUP with QoS 0, QoS 3, and total packets
 * larger than max_packet_size are rejected. */
bh_mqtt_status_t bh_mqtt_fixed_header_decode(const uint8_t *data,
                                              size_t len,
                                              size_t max_packet_size,
                                              bh_mqtt_fixed_header_t *out_header);

/* Packet codecs. Encode writes a complete packet into out and sets *out_len.
 * Decoders require an exact complete packet and return views into the input
 * buffer (no copies, no allocation). */
bh_mqtt_status_t bh_mqtt_encode_connect(const bh_mqtt_connect_t *connect,
                                         uint8_t *out,
                                         size_t out_cap,
                                         size_t *out_len);

bh_mqtt_status_t bh_mqtt_decode_connack(const uint8_t *packet,
                                         size_t len,
                                         bh_mqtt_connack_t *out);

bh_mqtt_status_t bh_mqtt_encode_publish_qos0(const bh_mqtt_publish_t *publish,
                                              uint8_t *out,
                                              size_t out_cap,
                                              size_t *out_len);

bh_mqtt_status_t bh_mqtt_decode_publish_qos0(const uint8_t *packet,
                                              size_t len,
                                              bh_mqtt_publish_t *out);

/* QoS 1 PUBLISH encode (packet identifier 1..65535, DUP and RETAIN flags). */
bh_mqtt_status_t bh_mqtt_encode_publish_qos1(const bh_mqtt_publish_t *publish,
                                              uint16_t packet_id,
                                              bool dup,
                                              uint8_t *out,
                                              size_t out_cap,
                                              size_t *out_len);

/* PUBACK decode: exact 4-byte packet, non-zero packet identifier. */
bh_mqtt_status_t bh_mqtt_decode_puback(const uint8_t *packet,
                                        size_t len,
                                        uint16_t *out_packet_id);

/* Client-side PUBACK encoding for received QoS 1 messages. */
bh_mqtt_status_t bh_mqtt_encode_puback(uint16_t packet_id,
                                        uint8_t *out,
                                        size_t out_cap,
                                        size_t *out_len);

/* Decode an incoming QoS 0 or QoS 1 PUBLISH. QoS 2 is rejected explicitly with
 * BH_MQTT_ERR_UNSUPPORTED_QOS. QoS 1 requires a non-zero packet identifier. */
bh_mqtt_status_t bh_mqtt_decode_publish(const uint8_t *packet,
                                         size_t len,
                                         bh_mqtt_incoming_publish_t *out);

/* Validate an MQTT topic filter, including '+' and '#' wildcard rules.
 * Topic names (PUBLISH) remain validated by the publish codecs and reject all
 * wildcards. */
bh_mqtt_status_t bh_mqtt_validate_topic_filter(const char *filter, size_t len);

/* SUBSCRIBE encoding for one topic filter with requested QoS 0 or 1. The
 * SUBACK decoder validates the packet identifier, exact packet length and
 * return codes (0, 1, 2 or 0x80). */
bh_mqtt_status_t bh_mqtt_encode_subscribe(const char *filter,
                                           size_t filter_len,
                                           uint8_t requested_qos,
                                           uint16_t packet_id,
                                           uint8_t *out,
                                           size_t out_cap,
                                           size_t *out_len);
bh_mqtt_status_t bh_mqtt_decode_suback(const uint8_t *packet,
                                        size_t len,
                                        uint16_t *out_packet_id,
                                        uint8_t *out_codes,
                                        size_t codes_cap,
                                        size_t *out_code_count);

/* UNSUBSCRIBE encoding for one topic filter and UNSUBACK decoding (exact
 * 4-byte packet, non-zero packet identifier). */
bh_mqtt_status_t bh_mqtt_encode_unsubscribe(const char *filter,
                                             size_t filter_len,
                                             uint16_t packet_id,
                                             uint8_t *out,
                                             size_t out_cap,
                                             size_t *out_len);
bh_mqtt_status_t bh_mqtt_decode_unsuback(const uint8_t *packet,
                                          size_t len,
                                          uint16_t *out_packet_id);

bh_mqtt_status_t bh_mqtt_encode_pingreq(uint8_t *out,
                                         size_t out_cap,
                                         size_t *out_len);

bh_mqtt_status_t bh_mqtt_decode_pingresp(const uint8_t *packet,
                                          size_t len);

bh_mqtt_status_t bh_mqtt_encode_disconnect(uint8_t *out,
                                            size_t out_cap,
                                            size_t *out_len);

/* Stream assembler.
 * - init/reset clear buffered bytes, counters and any latched fault.
 * - feed appends bytes into the caller-owned buffer. *consumed reports how
 *   many input bytes were accepted. If not all bytes fit it returns
 *   BH_MQTT_ERR_BUFFER_TOO_SMALL (some bytes may have been accepted; drain
 *   complete packets and feed the remainder).
 * - next returns the next complete packet and consumes its bytes from the
 *   stream. Returns BH_MQTT_NEED_MORE when no complete packet is available.
 *   A framing error (bad flags/type, bad Remaining Length, oversized packet,
 *   unsupported type or QoS, or an impossible fixed packet length) latches
 *   stream->fault, discards buffered bytes and returns that error; later
 *   calls return BH_MQTT_ERR_STREAM_FAULT until reset.
 * - The returned packet view is valid until the next feed/next/reset call. */
bh_mqtt_status_t bh_mqtt_stream_init(bh_mqtt_stream_t *stream,
                                      uint8_t *buffer,
                                      size_t buffer_cap,
                                      size_t max_packet_size);
bh_mqtt_status_t bh_mqtt_stream_init_mode(bh_mqtt_stream_t *stream,
                                           uint8_t *buffer,
                                           size_t buffer_cap,
                                           size_t max_packet_size,
                                           bh_mqtt_stream_mode_t mode);
bh_mqtt_status_t bh_mqtt_stream_reset(bh_mqtt_stream_t *stream);
bh_mqtt_status_t bh_mqtt_stream_feed(bh_mqtt_stream_t *stream,
                                      const uint8_t *data,
                                      size_t len,
                                      size_t *consumed);
bh_mqtt_status_t bh_mqtt_stream_next(bh_mqtt_stream_t *stream,
                                      bh_mqtt_stream_packet_t *out_packet);
/* Peek returns the next complete packet without consuming it. Consume advances
 * the stream past the most recently peeked packet. next() is peek()+consume().
 * This lets callers hold an unconsumed packet in the bounded stream buffer when
 * application receive capacity is temporarily unavailable. */
bh_mqtt_status_t bh_mqtt_stream_peek(bh_mqtt_stream_t *stream,
                                      bh_mqtt_stream_packet_t *out_packet);
bh_mqtt_status_t bh_mqtt_stream_consume(bh_mqtt_stream_t *stream,
                                         const bh_mqtt_stream_packet_t *packet);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_STACKS_MQTT_H */
