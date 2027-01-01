#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bharat/stacks/mqtt/mqtt.h"

static void expect_bytes(const uint8_t *a, const uint8_t *b, size_t n) {
    for (size_t i = 0u; i < n; i++) {
        assert(a[i] == b[i]);
    }
}

static void test_remaining_length(void) {
    static const struct {
        uint32_t value;
        uint8_t bytes[4];
        size_t len;
    } vectors[] = {
        {0u, {0x00u}, 1u},
        {127u, {0x7Fu}, 1u},
        {128u, {0x80u, 0x01u}, 2u},
        {16383u, {0xFFu, 0x7Fu}, 2u},
        {16384u, {0x80u, 0x80u, 0x01u}, 3u},
        {2097151u, {0xFFu, 0xFFu, 0x7Fu}, 3u},
        {2097152u, {0x80u, 0x80u, 0x80u, 0x01u}, 4u},
        {BH_MQTT_MAX_REMAINING_LENGTH, {0xFFu, 0xFFu, 0xFFu, 0x7Fu}, 4u},
    };
    for (size_t i = 0u; i < sizeof(vectors) / sizeof(vectors[0]); i++) {
        uint8_t out[4] = {0};
        size_t len = 0u;
        assert(bh_mqtt_remaining_length_encode(vectors[i].value, out, &len) == BH_MQTT_OK);
        assert(len == vectors[i].len);
        expect_bytes(out, vectors[i].bytes, len);

        uint32_t decoded = 0u;
        size_t decoded_len = 0u;
        assert(bh_mqtt_remaining_length_decode(out, len, &decoded, &decoded_len) == BH_MQTT_OK);
        assert(decoded == vectors[i].value && decoded_len == len);
    }

    uint8_t out[4] = {0};
    size_t len = 0u;
    assert(bh_mqtt_remaining_length_encode(BH_MQTT_MAX_REMAINING_LENGTH + 1u, out, &len) ==
           BH_MQTT_ERR_OVERFLOW);
    assert(bh_mqtt_remaining_length_encode(0u, NULL, &len) == BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_remaining_length_encode(0u, out, NULL) == BH_MQTT_ERR_INVALID_ARG);

    uint32_t value = 0u;
    size_t used = 0u;
    assert(bh_mqtt_remaining_length_decode(NULL, 1u, &value, &used) == BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_remaining_length_decode(out, 0u, &value, &used) == BH_MQTT_NEED_MORE);
    const uint8_t incomplete[] = {0x80u};
    assert(bh_mqtt_remaining_length_decode(incomplete, sizeof(incomplete), &value, &used) ==
           BH_MQTT_NEED_MORE);
    const uint8_t non_minimal[] = {0x80u, 0x00u};
    assert(bh_mqtt_remaining_length_decode(non_minimal, sizeof(non_minimal), &value, &used) ==
           BH_MQTT_ERR_BAD_REMAINING_LENGTH);
    const uint8_t too_long[] = {0x80u, 0x80u, 0x80u, 0x80u, 0x01u};
    assert(bh_mqtt_remaining_length_decode(too_long, sizeof(too_long), &value, &used) ==
           BH_MQTT_ERR_BAD_REMAINING_LENGTH);
    const uint8_t four_with_continuation[] = {0xFFu, 0xFFu, 0xFFu, 0xFFu};
    assert(bh_mqtt_remaining_length_decode(four_with_continuation,
                                           sizeof(four_with_continuation), &value, &used) ==
           BH_MQTT_ERR_BAD_REMAINING_LENGTH);
}

static void test_fixed_header(void) {
    bh_mqtt_fixed_header_t hdr;
    const uint8_t connect[] = {0x10u, 0x10u};
    assert(bh_mqtt_fixed_header_decode(connect, sizeof(connect), 64u, &hdr) == BH_MQTT_OK);
    assert(hdr.type == BH_MQTT_PACKET_CONNECT && hdr.flags == 0u &&
           hdr.remaining_length == 16u && hdr.header_len == 2u);

    const uint8_t publish_retain[] = {0x31u, 0x07u};
    assert(bh_mqtt_fixed_header_decode(publish_retain, sizeof(publish_retain), 64u, &hdr) ==
           BH_MQTT_OK);
    assert(hdr.type == BH_MQTT_PACKET_PUBLISH && hdr.retain && !hdr.dup && hdr.qos == 0u);

    const uint8_t publish_qos1[] = {0x3Au, 0x05u}; /* DUP=1, QoS=1 */
    assert(bh_mqtt_fixed_header_decode(publish_qos1, sizeof(publish_qos1), 64u, &hdr) ==
           BH_MQTT_OK);
    assert(hdr.qos == 1u && hdr.dup && !hdr.retain);

    const uint8_t pubrel[] = {0x62u, 0x02u};
    assert(bh_mqtt_fixed_header_decode(pubrel, sizeof(pubrel), 64u, &hdr) == BH_MQTT_OK);
    assert(hdr.type == BH_MQTT_PACKET_PUBREL && hdr.flags == 0x02u);

    /* Incomplete header waits for more bytes. */
    assert(bh_mqtt_fixed_header_decode(connect, 0u, 64u, &hdr) == BH_MQTT_NEED_MORE);
    assert(bh_mqtt_fixed_header_decode(connect, 1u, 64u, &hdr) == BH_MQTT_NEED_MORE);
    const uint8_t partial_rl[] = {0x30u, 0x80u};
    assert(bh_mqtt_fixed_header_decode(partial_rl, sizeof(partial_rl), 64u, &hdr) ==
           BH_MQTT_NEED_MORE);

    const uint8_t bad_type0[] = {0x00u, 0x00u};
    assert(bh_mqtt_fixed_header_decode(bad_type0, sizeof(bad_type0), 64u, &hdr) ==
           BH_MQTT_ERR_BAD_FRAME);
    const uint8_t bad_type15[] = {0xF0u, 0x00u};
    assert(bh_mqtt_fixed_header_decode(bad_type15, sizeof(bad_type15), 64u, &hdr) ==
           BH_MQTT_ERR_BAD_FRAME);
    const uint8_t bad_connect_flags[] = {0x11u, 0x00u};
    assert(bh_mqtt_fixed_header_decode(bad_connect_flags, sizeof(bad_connect_flags), 64u, &hdr) ==
           BH_MQTT_ERR_BAD_FRAME);
    const uint8_t bad_pubrel_flags[] = {0x60u, 0x00u};
    assert(bh_mqtt_fixed_header_decode(bad_pubrel_flags, sizeof(bad_pubrel_flags), 64u, &hdr) ==
           BH_MQTT_ERR_BAD_FRAME);
    const uint8_t publish_qos3[] = {0x36u, 0x00u};
    assert(bh_mqtt_fixed_header_decode(publish_qos3, sizeof(publish_qos3), 64u, &hdr) ==
           BH_MQTT_ERR_BAD_FRAME);
    const uint8_t publish_dup_qos0[] = {0x38u, 0x00u};
    assert(bh_mqtt_fixed_header_decode(publish_dup_qos0, sizeof(publish_dup_qos0), 64u, &hdr) ==
           BH_MQTT_ERR_BAD_FRAME);

    const uint8_t bad_rl[] = {0xC0u, 0x80u, 0x00u};
    assert(bh_mqtt_fixed_header_decode(bad_rl, sizeof(bad_rl), 64u, &hdr) ==
           BH_MQTT_ERR_BAD_REMAINING_LENGTH);

    const uint8_t publish_ok_small[] = {0x30u, 0x07u};
    assert(bh_mqtt_fixed_header_decode(publish_ok_small, sizeof(publish_ok_small), 9u, &hdr) ==
           BH_MQTT_OK);
}

static void test_fixed_header_limit(void) {
    bh_mqtt_fixed_header_t hdr;
    const uint8_t publish[] = {0x30u, 0x07u};
    assert(bh_mqtt_fixed_header_decode(publish, sizeof(publish), 8u, &hdr) ==
           BH_MQTT_ERR_PACKET_TOO_LARGE);
    assert(bh_mqtt_fixed_header_decode(publish, sizeof(publish), 9u, &hdr) == BH_MQTT_OK);
    assert(bh_mqtt_fixed_header_decode(publish, sizeof(publish), 0u, &hdr) ==
           BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_fixed_header_decode(NULL, 2u, 64u, &hdr) == BH_MQTT_ERR_INVALID_ARG);
}

static void test_connect_encode(void) {
    const char *client = "test";
    bh_mqtt_connect_t conn = {
        .client_id = client,
        .client_id_len = 4u,
        .keep_alive_s = 60u,
        .clean_session = true,
    };
    const uint8_t expected[] = {
        0x10u, 0x10u, 0x00u, 0x04u, 'M', 'Q', 'T', 'T', 0x04u, 0x02u,
        0x00u, 0x3Cu, 0x00u, 0x04u, 't', 'e', 's', 't',
    };
    uint8_t out[64];
    size_t len = 0u;
    assert(bh_mqtt_encode_connect(&conn, out, sizeof(out), &len) == BH_MQTT_OK);
    assert(len == sizeof(expected));
    expect_bytes(out, expected, len);

    /* Buffer boundary: exact size works, one byte less fails. */
    assert(bh_mqtt_encode_connect(&conn, out, len - 1u, &len) == BH_MQTT_ERR_BUFFER_TOO_SMALL);
    assert(bh_mqtt_encode_connect(&conn, out, len, &len) == BH_MQTT_OK);

    /* Maximum spec-mandatory client ID length (23 alphanumeric bytes). */
    const char *id23 = "abcdefghijklmnopqrstuvw";
    conn.client_id = id23;
    conn.client_id_len = 23u;
    assert(bh_mqtt_encode_connect(&conn, out, sizeof(out), &len) == BH_MQTT_OK);
    assert(len == 2u + 10u + 2u + 23u);

    /* Invalid arguments and unsupported features fail closed. */
    assert(bh_mqtt_encode_connect(NULL, out, sizeof(out), &len) == BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_encode_connect(&conn, NULL, sizeof(out), &len) == BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_encode_connect(&conn, out, sizeof(out), NULL) == BH_MQTT_ERR_INVALID_ARG);

    conn.client_id = "";
    conn.client_id_len = 0u;
    assert(bh_mqtt_encode_connect(&conn, out, sizeof(out), &len) ==
           BH_MQTT_ERR_INVALID_CLIENT_ID);
    conn.client_id = id23;
    conn.client_id_len = 24u;
    assert(bh_mqtt_encode_connect(&conn, out, sizeof(out), &len) ==
           BH_MQTT_ERR_INVALID_CLIENT_ID);
    conn.client_id = "bad_id";
    conn.client_id_len = 6u;
    assert(bh_mqtt_encode_connect(&conn, out, sizeof(out), &len) ==
           BH_MQTT_ERR_INVALID_CLIENT_ID);
    conn.client_id = "bad-id";
    conn.client_id_len = 6u;
    assert(bh_mqtt_encode_connect(&conn, out, sizeof(out), &len) ==
           BH_MQTT_ERR_INVALID_CLIENT_ID);
    conn.client_id = "ok";
    conn.client_id_len = 2u;
    conn.clean_session = false;
    assert(bh_mqtt_encode_connect(&conn, out, sizeof(out), &len) ==
           BH_MQTT_ERR_UNSUPPORTED_FEATURE);
}

static void test_connack_decode(void) {
    bh_mqtt_connack_t ack = {0};
    const uint8_t accepted[] = {0x20u, 0x02u, 0x00u, 0x00u};
    assert(bh_mqtt_decode_connack(accepted, sizeof(accepted), &ack) == BH_MQTT_OK);
    assert(!ack.session_present && ack.return_code == BH_MQTT_CONNACK_ACCEPTED);

    const uint8_t session_present[] = {0x20u, 0x02u, 0x01u, 0x00u};
    assert(bh_mqtt_decode_connack(session_present, sizeof(session_present), &ack) == BH_MQTT_OK);
    assert(ack.session_present && ack.return_code == 0u);

    for (uint8_t code = 1u; code <= 5u; code++) {
        const uint8_t rejected[] = {0x20u, 0x02u, 0x00u, code};
        assert(bh_mqtt_decode_connack(rejected, sizeof(rejected), &ack) == BH_MQTT_OK);
        assert(!ack.session_present && ack.return_code == code);
    }

    const uint8_t bad_reserved[] = {0x20u, 0x02u, 0x02u, 0x00u};
    assert(bh_mqtt_decode_connack(bad_reserved, sizeof(bad_reserved), &ack) ==
           BH_MQTT_ERR_BAD_FRAME);
    const uint8_t bad_code[] = {0x20u, 0x02u, 0x00u, 0x06u};
    assert(bh_mqtt_decode_connack(bad_code, sizeof(bad_code), &ack) == BH_MQTT_ERR_BAD_FRAME);
    const uint8_t bad_session[] = {0x20u, 0x02u, 0x01u, 0x05u};
    assert(bh_mqtt_decode_connack(bad_session, sizeof(bad_session), &ack) ==
           BH_MQTT_ERR_BAD_FRAME);
    const uint8_t bad_length[] = {0x20u, 0x03u, 0x00u, 0x00u, 0x00u};
    assert(bh_mqtt_decode_connack(bad_length, sizeof(bad_length), &ack) ==
           BH_MQTT_ERR_BAD_FRAME);
    const uint8_t truncated[] = {0x20u, 0x02u, 0x00u};
    assert(bh_mqtt_decode_connack(truncated, sizeof(truncated), &ack) == BH_MQTT_ERR_TRUNCATED);
    const uint8_t trailing[] = {0x20u, 0x02u, 0x00u, 0x00u, 0x00u};
    assert(bh_mqtt_decode_connack(trailing, sizeof(trailing), &ack) == BH_MQTT_ERR_BAD_FRAME);
    const uint8_t bad_flags[] = {0x21u, 0x02u, 0x00u, 0x00u};
    assert(bh_mqtt_decode_connack(bad_flags, sizeof(bad_flags), &ack) == BH_MQTT_ERR_BAD_FRAME);
    assert(bh_mqtt_decode_connack(accepted, sizeof(accepted), NULL) == BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_decode_connack(accepted, 0u, &ack) == BH_MQTT_ERR_TRUNCATED);
}

static void test_publish_codec(void) {
    const uint8_t payload[] = {'h', 'i'};
    bh_mqtt_publish_t pub = {
        .topic = "a/b",
        .topic_len = 3u,
        .payload = payload,
        .payload_len = 2u,
        .retain = false,
    };
    const uint8_t expected[] = {
        0x30u, 0x07u, 0x00u, 0x03u, 'a', '/', 'b', 'h', 'i',
    };
    uint8_t out[256];
    size_t len = 0u;
    assert(bh_mqtt_encode_publish_qos0(&pub, out, sizeof(out), &len) == BH_MQTT_OK);
    assert(len == sizeof(expected));
    expect_bytes(out, expected, len);

    bh_mqtt_publish_t decoded = {0};
    assert(bh_mqtt_decode_publish_qos0(out, len, &decoded) == BH_MQTT_OK);
    assert(decoded.topic_len == 3u && memcmp(decoded.topic, "a/b", 3u) == 0);
    assert(decoded.payload_len == 2u && memcmp(decoded.payload, "hi", 2u) == 0);
    assert(!decoded.retain);

    /* RETAIN flag and exact buffer boundary. */
    pub.retain = true;
    assert(bh_mqtt_encode_publish_qos0(&pub, out, len - 1u, &len) ==
           BH_MQTT_ERR_BUFFER_TOO_SMALL);
    assert(bh_mqtt_encode_publish_qos0(&pub, out, len, &len) == BH_MQTT_OK);
    assert(out[0] == 0x31u);
    assert(bh_mqtt_decode_publish_qos0(out, len, &decoded) == BH_MQTT_OK);
    assert(decoded.retain);

    /* Empty payload. */
    pub.payload = NULL;
    pub.payload_len = 0u;
    pub.retain = false;
    const uint8_t empty_expected[] = {0x30u, 0x03u, 0x00u, 0x01u, 'a'};
    pub.topic = "a";
    pub.topic_len = 1u;
    assert(bh_mqtt_encode_publish_qos0(&pub, out, sizeof(out), &len) == BH_MQTT_OK);
    assert(len == sizeof(empty_expected));
    expect_bytes(out, empty_expected, len);
    assert(bh_mqtt_decode_publish_qos0(out, len, &decoded) == BH_MQTT_OK);
    assert(decoded.payload_len == 0u && decoded.topic_len == 1u);

    /* Payload with embedded null bytes and arbitrary binary values. */
    const uint8_t binary[] = {0x00u, 0x7Fu, 0x00u, 0xFFu, 0x00u};
    pub.topic = "energy/meter01";
    pub.topic_len = 14u;
    pub.payload = binary;
    pub.payload_len = sizeof(binary);
    assert(bh_mqtt_encode_publish_qos0(&pub, out, sizeof(out), &len) == BH_MQTT_OK);
    assert(bh_mqtt_decode_publish_qos0(out, len, &decoded) == BH_MQTT_OK);
    assert(decoded.payload_len == sizeof(binary));
    expect_bytes(decoded.payload, binary, sizeof(binary));
    assert(memcmp(decoded.topic, "energy/meter01", 14u) == 0);

    /* Valid multi-byte UTF-8 topic. */
    const char *utf8_topic = "temp/\xC2\xB0""C";
    pub.topic = utf8_topic;
    pub.topic_len = strlen(utf8_topic);
    pub.payload = payload;
    pub.payload_len = 2u;
    assert(bh_mqtt_encode_publish_qos0(&pub, out, sizeof(out), &len) == BH_MQTT_OK);
    assert(bh_mqtt_decode_publish_qos0(out, len, &decoded) == BH_MQTT_OK);
    assert(decoded.topic_len == strlen(utf8_topic));

    /* Invalid topics and arguments. */
    pub.topic = "";
    pub.topic_len = 0u;
    assert(bh_mqtt_encode_publish_qos0(&pub, out, sizeof(out), &len) ==
           BH_MQTT_ERR_INVALID_TOPIC);
    pub.topic = "a/+/b";
    pub.topic_len = 5u;
    assert(bh_mqtt_encode_publish_qos0(&pub, out, sizeof(out), &len) ==
           BH_MQTT_ERR_INVALID_TOPIC);
    pub.topic = "a/#";
    pub.topic_len = 3u;
    assert(bh_mqtt_encode_publish_qos0(&pub, out, sizeof(out), &len) ==
           BH_MQTT_ERR_INVALID_TOPIC);
    pub.topic = "a\0b";
    pub.topic_len = 3u;
    assert(bh_mqtt_encode_publish_qos0(&pub, out, sizeof(out), &len) == BH_MQTT_ERR_BAD_UTF8);
    const char *invalid_utf8 = "\xC0\x80"; /* overlong null */
    pub.topic = invalid_utf8;
    pub.topic_len = 2u;
    assert(bh_mqtt_encode_publish_qos0(&pub, out, sizeof(out), &len) == BH_MQTT_ERR_BAD_UTF8);
    const char *surrogate = "\xED\xA0\x80"; /* U+D800 */
    pub.topic = surrogate;
    pub.topic_len = 3u;
    assert(bh_mqtt_encode_publish_qos0(&pub, out, sizeof(out), &len) == BH_MQTT_ERR_BAD_UTF8);
    pub.topic = "a";
    pub.topic_len = 65536u;
    assert(bh_mqtt_encode_publish_qos0(&pub, out, sizeof(out), &len) ==
           BH_MQTT_ERR_INVALID_TOPIC);
    assert(bh_mqtt_encode_publish_qos0(NULL, out, sizeof(out), &len) ==
           BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_encode_publish_qos0(&pub, NULL, sizeof(out), &len) ==
           BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_encode_publish_qos0(&pub, out, sizeof(out), NULL) ==
           BH_MQTT_ERR_INVALID_ARG);

    /* Protocol length overflow is rejected before any write. */
    pub.topic = "a";
    pub.topic_len = 1u;
    pub.payload = payload;
    pub.payload_len = BH_MQTT_MAX_REMAINING_LENGTH;
    assert(bh_mqtt_encode_publish_qos0(&pub, out, sizeof(out), &len) == BH_MQTT_ERR_OVERFLOW);
    pub.payload_len = (size_t)-1;
    assert(bh_mqtt_encode_publish_qos0(&pub, out, sizeof(out), &len) == BH_MQTT_ERR_OVERFLOW);
    pub.payload = NULL;
    pub.payload_len = 1u;
    assert(bh_mqtt_encode_publish_qos0(&pub, out, sizeof(out), &len) ==
           BH_MQTT_ERR_INVALID_ARG);

    /* Decoder rejects malformed packets. */
    pub.payload = payload;
    pub.payload_len = 2u;
    pub.topic = "a/b";
    pub.topic_len = 3u;
    pub.retain = false;
    assert(bh_mqtt_encode_publish_qos0(&pub, out, sizeof(out), &len) == BH_MQTT_OK);
    assert(bh_mqtt_decode_publish_qos0(out, len - 1u, &decoded) == BH_MQTT_ERR_TRUNCATED);
    uint8_t trailing[32];
    memcpy(trailing, out, len);
    trailing[len] = 0x00u;
    assert(bh_mqtt_decode_publish_qos0(trailing, len + 1u, &decoded) == BH_MQTT_ERR_BAD_FRAME);
    assert(bh_mqtt_decode_publish_qos0(out, 0u, &decoded) == BH_MQTT_ERR_TRUNCATED);

    /* QoS 1 and QoS 2 are explicitly unsupported. */
    const uint8_t qos1[] = {0x32u, 0x05u, 0x00u, 0x03u, 'a', '/', 'b'};
    assert(bh_mqtt_decode_publish_qos0(qos1, sizeof(qos1), &decoded) ==
           BH_MQTT_ERR_UNSUPPORTED_QOS);
    const uint8_t qos2[] = {0x34u, 0x05u, 0x00u, 0x03u, 'a', '/', 'b'};
    assert(bh_mqtt_decode_publish_qos0(qos2, sizeof(qos2), &decoded) ==
           BH_MQTT_ERR_UNSUPPORTED_QOS);
    const uint8_t dup_qos0[] = {0x38u, 0x05u, 0x00u, 0x03u, 'a', '/', 'b'};
    assert(bh_mqtt_decode_publish_qos0(dup_qos0, sizeof(dup_qos0), &decoded) ==
           BH_MQTT_ERR_BAD_FRAME);
    const uint8_t wrong_type[] = {0x20u, 0x02u, 0x00u, 0x00u};
    assert(bh_mqtt_decode_publish_qos0(wrong_type, sizeof(wrong_type), &decoded) ==
           BH_MQTT_ERR_BAD_FRAME);

    /* Declared topic length larger than the packet. */
    const uint8_t bad_topic_len[] = {0x30u, 0x04u, 0x00u, 0x05u, 'a', 'b'};
    assert(bh_mqtt_decode_publish_qos0(bad_topic_len, sizeof(bad_topic_len), &decoded) ==
           BH_MQTT_ERR_BAD_FRAME);
    /* Zero topic length. */
    const uint8_t zero_topic_len[] = {0x30u, 0x02u, 0x00u, 0x00u};
    assert(bh_mqtt_decode_publish_qos0(zero_topic_len, sizeof(zero_topic_len), &decoded) ==
           BH_MQTT_ERR_INVALID_TOPIC);
    /* Wildcards in a decoded topic are invalid. */
    const uint8_t wildcard[] = {0x30u, 0x05u, 0x00u, 0x03u, 'a', '+', 'b'};
    assert(bh_mqtt_decode_publish_qos0(wildcard, sizeof(wildcard), &decoded) ==
           BH_MQTT_ERR_INVALID_TOPIC);
    const uint8_t null_topic[] = {0x30u, 0x04u, 0x00u, 0x02u, 'a', 0x00u};
    assert(bh_mqtt_decode_publish_qos0(null_topic, sizeof(null_topic), &decoded) ==
           BH_MQTT_ERR_BAD_UTF8);
    assert(bh_mqtt_decode_publish_qos0(NULL, len, &decoded) == BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_decode_publish_qos0(out, len, NULL) == BH_MQTT_ERR_INVALID_ARG);
}

static void test_publish_qos1_and_puback(void) {
    const uint8_t payload[] = {'h', 'i'};
    bh_mqtt_publish_t pub = {
        .topic = "a/b",
        .topic_len = 3u,
        .payload = payload,
        .payload_len = 2u,
        .retain = false,
    };
    const uint8_t expected[] = {
        0x32u, 0x09u, 0x00u, 0x03u, 'a', '/', 'b', 0x12u, 0x34u, 'h', 'i',
    };
    uint8_t out[64];
    size_t len = 0u;
    assert(bh_mqtt_encode_publish_qos1(&pub, 0x1234u, false, out, sizeof(out), &len) ==
           BH_MQTT_OK);
    assert(len == sizeof(expected));
    expect_bytes(out, expected, len);

    /* DUP and RETAIN flags with QoS 1. */
    pub.retain = true;
    assert(bh_mqtt_encode_publish_qos1(&pub, 1u, true, out, sizeof(out), &len) ==
           BH_MQTT_OK);
    assert(out[0] == 0x3Bu);
    assert(out[7] == 0x00u && out[8] == 0x01u);
    assert(bh_mqtt_encode_publish_qos1(&pub, 1u, false, out, len - 1u, &len) ==
           BH_MQTT_ERR_BUFFER_TOO_SMALL);
    assert(bh_mqtt_encode_publish_qos1(&pub, 1u, false, out, len, &len) == BH_MQTT_OK);

    /* Packet identifier must be non-zero. */
    assert(bh_mqtt_encode_publish_qos1(&pub, 0u, false, out, sizeof(out), &len) ==
           BH_MQTT_ERR_INVALID_ARG);
    pub.topic = "a/+/b";
    pub.topic_len = 5u;
    assert(bh_mqtt_encode_publish_qos1(&pub, 1u, false, out, sizeof(out), &len) ==
           BH_MQTT_ERR_INVALID_TOPIC);
    pub.topic = "a";
    pub.topic_len = 1u;
    pub.payload = NULL;
    pub.payload_len = 1u;
    assert(bh_mqtt_encode_publish_qos1(&pub, 1u, false, out, sizeof(out), &len) ==
           BH_MQTT_ERR_INVALID_ARG);
    pub.payload = payload;
    pub.payload_len = BH_MQTT_MAX_REMAINING_LENGTH;
    assert(bh_mqtt_encode_publish_qos1(&pub, 1u, false, out, sizeof(out), &len) ==
           BH_MQTT_ERR_OVERFLOW);
    assert(bh_mqtt_encode_publish_qos1(NULL, 1u, false, out, sizeof(out), &len) ==
           BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_encode_publish_qos1(&pub, 1u, false, out, sizeof(out), NULL) ==
           BH_MQTT_ERR_INVALID_ARG);

    /* PUBACK decoding. */
    const uint8_t puback[] = {0x40u, 0x02u, 0x12u, 0x34u};
    uint16_t packet_id = 0u;
    assert(bh_mqtt_decode_puback(puback, sizeof(puback), &packet_id) == BH_MQTT_OK);
    assert(packet_id == 0x1234u);
    const uint8_t puback_zero_id[] = {0x40u, 0x02u, 0x00u, 0x00u};
    assert(bh_mqtt_decode_puback(puback_zero_id, sizeof(puback_zero_id), &packet_id) ==
           BH_MQTT_ERR_BAD_FRAME);
    const uint8_t puback_bad_flags[] = {0x41u, 0x02u, 0x00u, 0x01u};
    assert(bh_mqtt_decode_puback(puback_bad_flags, sizeof(puback_bad_flags), &packet_id) ==
           BH_MQTT_ERR_BAD_FRAME);
    const uint8_t puback_bad_len[] = {0x40u, 0x03u, 0x00u, 0x01u, 0x00u};
    assert(bh_mqtt_decode_puback(puback_bad_len, sizeof(puback_bad_len), &packet_id) ==
           BH_MQTT_ERR_BAD_FRAME);
    assert(bh_mqtt_decode_puback(puback, sizeof(puback) - 1u, &packet_id) ==
           BH_MQTT_ERR_TRUNCATED);
    const uint8_t puback_trailing[] = {0x40u, 0x02u, 0x00u, 0x01u, 0x00u};
    assert(bh_mqtt_decode_puback(puback_trailing, sizeof(puback_trailing), &packet_id) ==
           BH_MQTT_ERR_BAD_FRAME);
    const uint8_t pingresp[] = {0xD0u, 0x00u};
    assert(bh_mqtt_decode_puback(pingresp, sizeof(pingresp), &packet_id) ==
           BH_MQTT_ERR_BAD_FRAME);
    assert(bh_mqtt_decode_puback(NULL, 4u, &packet_id) == BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_decode_puback(puback, sizeof(puback), NULL) == BH_MQTT_ERR_INVALID_ARG);
}

static void test_simple_control_packets(void) {
    uint8_t out[8];
    size_t len = 0u;
    assert(bh_mqtt_encode_pingreq(out, sizeof(out), &len) == BH_MQTT_OK);
    assert(len == 2u && out[0] == 0xC0u && out[1] == 0x00u);
    assert(bh_mqtt_encode_pingreq(out, 1u, &len) == BH_MQTT_ERR_BUFFER_TOO_SMALL);
    assert(bh_mqtt_encode_pingreq(NULL, sizeof(out), &len) == BH_MQTT_ERR_INVALID_ARG);

    assert(bh_mqtt_encode_disconnect(out, sizeof(out), &len) == BH_MQTT_OK);
    assert(len == 2u && out[0] == 0xE0u && out[1] == 0x00u);
    assert(bh_mqtt_encode_disconnect(out, 1u, &len) == BH_MQTT_ERR_BUFFER_TOO_SMALL);

    const uint8_t pingresp[] = {0xD0u, 0x00u};
    assert(bh_mqtt_decode_pingresp(pingresp, sizeof(pingresp)) == BH_MQTT_OK);
    assert(bh_mqtt_decode_pingresp(pingresp, 1u) == BH_MQTT_ERR_TRUNCATED);
    assert(bh_mqtt_decode_pingresp(pingresp, 0u) == BH_MQTT_ERR_TRUNCATED);
    const uint8_t pingresp_trailing[] = {0xD0u, 0x00u, 0x00u};
    assert(bh_mqtt_decode_pingresp(pingresp_trailing, sizeof(pingresp_trailing)) ==
           BH_MQTT_ERR_BAD_FRAME);
    const uint8_t pingresp_bad_len[] = {0xD0u, 0x01u, 0x00u};
    assert(bh_mqtt_decode_pingresp(pingresp_bad_len, sizeof(pingresp_bad_len)) ==
           BH_MQTT_ERR_BAD_FRAME);
    const uint8_t pingreq[] = {0xC0u, 0x00u};
    assert(bh_mqtt_decode_pingresp(pingreq, sizeof(pingreq)) == BH_MQTT_ERR_BAD_FRAME);
    const uint8_t bad_flags[] = {0xD1u, 0x00u};
    assert(bh_mqtt_decode_pingresp(bad_flags, sizeof(bad_flags)) == BH_MQTT_ERR_BAD_FRAME);
    assert(bh_mqtt_decode_pingresp(NULL, 2u) == BH_MQTT_ERR_INVALID_ARG);
}

static void test_subscription_and_incoming_codec(void) {
    /* Topic-filter validation with single- and multi-level wildcards. */
    static const char *valid_filters[] = {
        "#", "+", "a/#", "a/+/b", "/+", "a//b", "sport/tennis/#", "+/+/+",
    };
    for (size_t i = 0u; i < sizeof(valid_filters) / sizeof(valid_filters[0]); i++) {
        const char *f = valid_filters[i];
        assert(bh_mqtt_validate_topic_filter(f, strlen(f)) == BH_MQTT_OK);
    }
    static const char *invalid_filters[] = {
        "", "a#", "#/a", "a/#/b", "a+", "a/+b", "a/b+", "a/#b", "a/++",
    };
    for (size_t i = 0u; i < sizeof(invalid_filters) / sizeof(invalid_filters[0]); i++) {
        const char *f = invalid_filters[i];
        assert(bh_mqtt_validate_topic_filter(f, strlen(f)) == BH_MQTT_ERR_INVALID_TOPIC);
    }
    assert(bh_mqtt_validate_topic_filter(NULL, 3u) == BH_MQTT_ERR_INVALID_TOPIC);
    const char bad_utf8[] = "a/\xC0\xAF";
    assert(bh_mqtt_validate_topic_filter(bad_utf8, sizeof(bad_utf8) - 1u) ==
           BH_MQTT_ERR_BAD_UTF8);

    /* SUBSCRIBE encoding for one filter. */
    uint8_t out[64];
    size_t len = 0u;
    const uint8_t sub_expected[] = {
        0x82u, 0x08u, 0x12u, 0x34u, 0x00u, 0x03u, 'a', '/', '+', 0x01u,
    };
    assert(bh_mqtt_encode_subscribe("a/+", 3u, 1u, 0x1234u, out, sizeof(out), &len) ==
           BH_MQTT_OK);
    assert(len == sizeof(sub_expected));
    expect_bytes(out, sub_expected, len);
    assert(bh_mqtt_encode_subscribe("a/+", 3u, 1u, 0x1234u, out, len - 1u, &len) ==
           BH_MQTT_ERR_BUFFER_TOO_SMALL);
    assert(bh_mqtt_encode_subscribe("a/+", 3u, 2u, 1u, out, sizeof(out), &len) ==
           BH_MQTT_ERR_UNSUPPORTED_QOS);
    assert(bh_mqtt_encode_subscribe("a/+", 3u, 1u, 0u, out, sizeof(out), &len) ==
           BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_encode_subscribe("a/#/b", 5u, 1u, 1u, out, sizeof(out), &len) ==
           BH_MQTT_ERR_INVALID_TOPIC);
    assert(bh_mqtt_encode_subscribe(NULL, 1u, 0u, 1u, out, sizeof(out), &len) ==
           BH_MQTT_ERR_INVALID_ARG);

    /* SUBACK decoding: packet id and return codes. */
    const uint8_t suback[] = {0x90u, 0x04u, 0x12u, 0x34u, 0x01u, 0x80u};
    uint16_t id = 0u;
    uint8_t codes[4] = {0};
    size_t count = 0u;
    assert(bh_mqtt_decode_suback(suback, sizeof(suback), &id, codes, sizeof(codes),
                                 &count) == BH_MQTT_OK);
    assert(id == 0x1234u && count == 2u && codes[0] == 0x01u && codes[1] == 0x80u);
    assert(bh_mqtt_decode_suback(suback, sizeof(suback), &id, codes, 1u, &count) ==
           BH_MQTT_ERR_BUFFER_TOO_SMALL);
    const uint8_t suback_bad_code[] = {0x90u, 0x03u, 0x00u, 0x01u, 0x03u};
    assert(bh_mqtt_decode_suback(suback_bad_code, sizeof(suback_bad_code),
                                 &id, codes, sizeof(codes), &count) ==
           BH_MQTT_ERR_BAD_FRAME);
    const uint8_t suback_zero_id[] = {0x90u, 0x03u, 0x00u, 0x00u, 0x00u};
    assert(bh_mqtt_decode_suback(suback_zero_id, sizeof(suback_zero_id),
                                 &id, codes, sizeof(codes), &count) ==
           BH_MQTT_ERR_BAD_FRAME);
    const uint8_t suback_short[] = {0x90u, 0x02u, 0x00u, 0x01u};
    assert(bh_mqtt_decode_suback(suback_short, sizeof(suback_short),
                                 &id, codes, sizeof(codes), &count) ==
           BH_MQTT_ERR_BAD_FRAME);
    const uint8_t suback_bad_flags[] = {0x91u, 0x03u, 0x00u, 0x01u, 0x00u};
    assert(bh_mqtt_decode_suback(suback_bad_flags, sizeof(suback_bad_flags),
                                 &id, codes, sizeof(codes), &count) ==
           BH_MQTT_ERR_BAD_FRAME);
    assert(bh_mqtt_decode_suback(suback, sizeof(suback) - 1u,
                                 &id, codes, sizeof(codes), &count) ==
           BH_MQTT_ERR_TRUNCATED);
    const uint8_t suback_trailing[] = {0x90u, 0x03u, 0x00u, 0x01u, 0x00u, 0x00u};
    assert(bh_mqtt_decode_suback(suback_trailing, sizeof(suback_trailing),
                                 &id, codes, sizeof(codes), &count) ==
           BH_MQTT_ERR_BAD_FRAME);

    /* UNSUBSCRIBE encoding and UNSUBACK decoding. */
    const uint8_t unsub_expected[] = {
        0xA2u, 0x07u, 0x00u, 0x01u, 0x00u, 0x03u, 'a', '/', '#',
    };
    assert(bh_mqtt_encode_unsubscribe("a/#", 3u, 1u, out, sizeof(out), &len) ==
           BH_MQTT_OK);
    assert(len == sizeof(unsub_expected));
    expect_bytes(out, unsub_expected, len);
    assert(bh_mqtt_encode_unsubscribe("a/#", 3u, 0u, out, sizeof(out), &len) ==
           BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_encode_unsubscribe("a/#/b", 5u, 1u, out, sizeof(out), &len) ==
           BH_MQTT_ERR_INVALID_TOPIC);
    const uint8_t unsuback[] = {0xB0u, 0x02u, 0x00u, 0x09u};
    assert(bh_mqtt_decode_unsuback(unsuback, sizeof(unsuback), &id) == BH_MQTT_OK);
    assert(id == 9u);
    const uint8_t unsuback_zero_id[] = {0xB0u, 0x02u, 0x00u, 0x00u};
    assert(bh_mqtt_decode_unsuback(unsuback_zero_id, sizeof(unsuback_zero_id), &id) ==
           BH_MQTT_ERR_BAD_FRAME);
    const uint8_t unsuback_bad_flags[] = {0xB2u, 0x02u, 0x00u, 0x01u};
    assert(bh_mqtt_decode_unsuback(unsuback_bad_flags, sizeof(unsuback_bad_flags), &id) ==
           BH_MQTT_ERR_BAD_FRAME);
    assert(bh_mqtt_decode_unsuback(unsuback, sizeof(unsuback) - 1u, &id) ==
           BH_MQTT_ERR_TRUNCATED);
    const uint8_t unsuback_trailing[] = {0xB0u, 0x02u, 0x00u, 0x01u, 0x00u};
    assert(bh_mqtt_decode_unsuback(unsuback_trailing, sizeof(unsuback_trailing), &id) ==
           BH_MQTT_ERR_BAD_FRAME);

    /* Client PUBACK encoding. */
    const uint8_t puback_expected[] = {0x40u, 0x02u, 0x12u, 0x34u};
    assert(bh_mqtt_encode_puback(0x1234u, out, sizeof(out), &len) == BH_MQTT_OK);
    assert(len == 4u);
    expect_bytes(out, puback_expected, len);
    assert(bh_mqtt_encode_puback(0u, out, sizeof(out), &len) == BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_encode_puback(1u, out, 3u, &len) == BH_MQTT_ERR_BUFFER_TOO_SMALL);
    assert(bh_mqtt_encode_puback(1u, NULL, 4u, &len) == BH_MQTT_ERR_INVALID_ARG);

    /* Incoming QoS 0 and QoS 1 PUBLISH decoding. */
    bh_mqtt_incoming_publish_t in = {0};
    const uint8_t in_qos0[] = {
        0x30u, 0x07u, 0x00u, 0x03u, 'a', '/', 'b', 'x', 'y',
    };
    assert(bh_mqtt_decode_publish(in_qos0, sizeof(in_qos0), &in) == BH_MQTT_OK);
    assert(in.qos == 0u && in.packet_id == 0u && in.topic_len == 3u &&
           memcmp(in.topic, "a/b", 3u) == 0 && in.payload_len == 2u &&
           memcmp(in.payload, "xy", 2u) == 0 && !in.dup && !in.retain);
    const uint8_t in_qos1[] = {
        0x3Au, 0x09u, 0x00u, 0x03u, 'a', '/', 'b', 0x12u, 0x34u, 'x', 'y',
    };
    assert(bh_mqtt_decode_publish(in_qos1, sizeof(in_qos1), &in) == BH_MQTT_OK);
    assert(in.qos == 1u && in.packet_id == 0x1234u && in.dup && !in.retain &&
           in.topic_len == 3u && in.payload_len == 2u &&
           memcmp(in.payload, "xy", 2u) == 0);
    const uint8_t in_qos1_zero_id[] = {
        0x32u, 0x09u, 0x00u, 0x03u, 'a', '/', 'b', 0x00u, 0x00u, 'x', 'y',
    };
    assert(bh_mqtt_decode_publish(in_qos1_zero_id, sizeof(in_qos1_zero_id), &in) ==
           BH_MQTT_ERR_BAD_FRAME);
    const uint8_t in_qos2[] = {
        0x34u, 0x09u, 0x00u, 0x03u, 'a', '/', 'b', 0x00u, 0x01u, 'x', 'y',
    };
    assert(bh_mqtt_decode_publish(in_qos2, sizeof(in_qos2), &in) ==
           BH_MQTT_ERR_UNSUPPORTED_QOS);
    const uint8_t in_wildcard_topic[] = {
        0x30u, 0x05u, 0x00u, 0x03u, 'a', '/', '#',
    };
    assert(bh_mqtt_decode_publish(in_wildcard_topic, sizeof(in_wildcard_topic), &in) ==
           BH_MQTT_ERR_INVALID_TOPIC);
    const uint8_t in_qos1_short[] = {
        0x32u, 0x04u, 0x00u, 0x01u, 'a', 0x00u,
    };
    assert(bh_mqtt_decode_publish(in_qos1_short, sizeof(in_qos1_short), &in) ==
           BH_MQTT_ERR_BAD_FRAME);
    assert(bh_mqtt_decode_publish(in_qos1, sizeof(in_qos1) - 1u, &in) ==
           BH_MQTT_ERR_TRUNCATED);
    const uint8_t in_trailing[] = {
        0x30u, 0x03u, 0x00u, 0x01u, 'a', 0x00u,
    };
    assert(bh_mqtt_decode_publish(in_trailing, sizeof(in_trailing), &in) ==
           BH_MQTT_ERR_BAD_FRAME);
    assert(bh_mqtt_decode_publish(NULL, 0u, &in) == BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_decode_publish(in_qos0, sizeof(in_qos0), NULL) ==
           BH_MQTT_ERR_INVALID_ARG);
}

int main(void) {
    test_remaining_length();
    test_fixed_header();
    test_fixed_header_limit();
    test_connect_encode();
    test_connack_decode();
    test_publish_codec();
    test_publish_qos1_and_puback();
    test_simple_control_packets();
    test_subscription_and_incoming_codec();
    printf("PASS: test_mqtt_codec (remaining length, fixed header, CONNECT, CONNACK, PUBLISH QoS0/QoS1, PUBACK, SUBSCRIBE/SUBACK, UNSUBSCRIBE/UNSUBACK, topic filters, PING, DISCONNECT)\n");
    return 0;
}
