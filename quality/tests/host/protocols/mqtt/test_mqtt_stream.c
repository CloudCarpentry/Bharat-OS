#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bharat/stacks/mqtt/mqtt.h"

#define TEST_BUF_CAP 512u

typedef struct {
    uint8_t buf[TEST_BUF_CAP];
    size_t len;
} pkt_t;

static pkt_t make_connect(void) {
    pkt_t p;
    const char *id = "bharatmeter01";
    bh_mqtt_connect_t c = {
        .client_id = id,
        .client_id_len = strlen(id),
        .keep_alive_s = 60u,
        .clean_session = true,
    };
    p.len = sizeof(p.buf);
    assert(bh_mqtt_encode_connect(&c, p.buf, sizeof(p.buf), &p.len) == BH_MQTT_OK);
    return p;
}

static pkt_t make_publish(const char *topic, const uint8_t *payload, size_t payload_len, bool retain) {
    pkt_t p;
    bh_mqtt_publish_t pub = {
        .topic = topic,
        .topic_len = strlen(topic),
        .payload = payload,
        .payload_len = payload_len,
        .retain = retain,
    };
    p.len = sizeof(p.buf);
    assert(bh_mqtt_encode_publish_qos0(&pub, p.buf, sizeof(p.buf), &p.len) == BH_MQTT_OK);
    return p;
}

static void test_stream_init_and_reset(void) {
    uint8_t buf[64];
    bh_mqtt_stream_t s;
    assert(bh_mqtt_stream_init(NULL, buf, sizeof(buf), 64u) == BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_stream_init(&s, NULL, sizeof(buf), 64u) == BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_stream_init(&s, buf, 4u, 4u) == BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_stream_init(&s, buf, 16u, 32u) == BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_stream_init(&s, buf, 16u, BH_MQTT_MAX_PACKET_SIZE) ==
           BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_stream_init(&s, buf, sizeof(buf), 64u) == BH_MQTT_OK);
    assert(s.head == 0u && s.tail == 0u && s.fault == BH_MQTT_OK && s.packets_parsed == 0u);
    assert(bh_mqtt_stream_reset(NULL) == BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_stream_reset(&s) == BH_MQTT_OK);
    bh_mqtt_stream_t uninit = {0};
    assert(bh_mqtt_stream_reset(&uninit) == BH_MQTT_ERR_INVALID_ARG);
}

static void test_fragmentation_every_byte(void) {
    uint8_t buf[TEST_BUF_CAP];
    bh_mqtt_stream_t s;
    assert(bh_mqtt_stream_init(&s, buf, sizeof(buf), TEST_BUF_CAP) == BH_MQTT_OK);

    pkt_t connect = make_connect();
    const uint8_t connack_bytes[] = {0x20u, 0x02u, 0x00u, 0x00u};
    pkt_t connack = {.len = sizeof(connack_bytes)};
    memcpy(connack.buf, connack_bytes, sizeof(connack_bytes));

    const uint8_t payload[] = {'h', 'i'};
    pkt_t publish = make_publish("a/b", payload, sizeof(payload), false);
    pkt_t publish_retain = make_publish("energy/meter01", payload, sizeof(payload), true);
    pkt_t publish_empty = make_publish("a", NULL, 0u, false);
    const uint8_t bin[] = {0x00u, 0xFFu, 0x00u};
    pkt_t publish_bin = make_publish("bin", bin, sizeof(bin), false);

    const uint8_t pingreq_bytes[] = {0xC0u, 0x00u};
    pkt_t pingreq = {.len = 2u};
    memcpy(pingreq.buf, pingreq_bytes, 2u);
    const uint8_t pingresp_bytes[] = {0xD0u, 0x00u};
    pkt_t pingresp = {.len = 2u};
    memcpy(pingresp.buf, pingresp_bytes, 2u);
    const uint8_t disconnect_bytes[] = {0xE0u, 0x00u};
    pkt_t disconnect = {.len = 2u};
    memcpy(disconnect.buf, disconnect_bytes, 2u);

    const pkt_t *packets[] = {
        &connect, &connack, &publish, &publish_retain, &publish_empty,
        &publish_bin, &pingreq, &pingresp, &disconnect,
    };
    const bh_mqtt_packet_type_t expected_types[] = {
        BH_MQTT_PACKET_CONNECT, BH_MQTT_PACKET_CONNACK, BH_MQTT_PACKET_PUBLISH,
        BH_MQTT_PACKET_PUBLISH, BH_MQTT_PACKET_PUBLISH, BH_MQTT_PACKET_PUBLISH,
        BH_MQTT_PACKET_PINGREQ, BH_MQTT_PACKET_PINGRESP, BH_MQTT_PACKET_DISCONNECT,
    };

    for (size_t p = 0u; p < sizeof(packets) / sizeof(packets[0]); p++) {
        assert(bh_mqtt_stream_reset(&s) == BH_MQTT_OK);
        bh_mqtt_stream_packet_t pkt = {0};
        for (size_t i = 0u; i < packets[p]->len; i++) {
            size_t consumed = 999u;
            assert(bh_mqtt_stream_feed(&s, packets[p]->buf + i, 1u, &consumed) == BH_MQTT_OK);
            assert(consumed == 1u);
            const bh_mqtt_status_t st = bh_mqtt_stream_next(&s, &pkt);
            if (i + 1u < packets[p]->len) {
                assert(st == BH_MQTT_NEED_MORE);
            } else {
                assert(st == BH_MQTT_OK);
            }
        }
        assert(pkt.type == expected_types[p]);
        assert(pkt.len == packets[p]->len);
        assert(memcmp(pkt.data, packets[p]->buf, pkt.len) == 0);
        assert(s.packets_parsed == 1u && s.bytes_consumed == packets[p]->len);
        assert(s.head == 0u && s.tail == 0u && s.fault == BH_MQTT_OK);
        assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_NEED_MORE);
    }

    /* Decode views returned by the stream assembler. */
    assert(bh_mqtt_stream_reset(&s) == BH_MQTT_OK);
    size_t consumed = 0u;
    assert(bh_mqtt_stream_feed(&s, publish.buf, publish.len, &consumed) == BH_MQTT_OK);
    assert(consumed == publish.len);
    bh_mqtt_stream_packet_t view = {0};
    assert(bh_mqtt_stream_next(&s, &view) == BH_MQTT_OK);
    bh_mqtt_publish_t decoded = {0};
    assert(bh_mqtt_decode_publish_qos0(view.data, view.len, &decoded) == BH_MQTT_OK);
    assert(decoded.topic_len == 3u && memcmp(decoded.topic, "a/b", 3u) == 0);
    assert(decoded.payload_len == 2u && memcmp(decoded.payload, "hi", 2u) == 0);
}

static void test_fragmented_remaining_length_and_multiple_packets(void) {
    uint8_t buf[TEST_BUF_CAP];
    bh_mqtt_stream_t s;
    assert(bh_mqtt_stream_init(&s, buf, sizeof(buf), TEST_BUF_CAP) == BH_MQTT_OK);

    /* Remaining Length 133 needs two bytes: 0x85 0x01. */
    uint8_t payload[130];
    memset(payload, 0x00u, sizeof(payload));
    pkt_t big = make_publish("a", payload, sizeof(payload), false);
    assert(big.len == 136u);
    assert(big.buf[0] == 0x30u && big.buf[1] == 0x85u && big.buf[2] == 0x01u);

    bh_mqtt_stream_packet_t pkt = {0};
    size_t consumed = 0u;
    assert(bh_mqtt_stream_feed(&s, big.buf, 1u, &consumed) == BH_MQTT_OK);
    assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_NEED_MORE);
    assert(bh_mqtt_stream_feed(&s, big.buf + 1u, 1u, &consumed) == BH_MQTT_OK);
    assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_NEED_MORE);
    assert(bh_mqtt_stream_feed(&s, big.buf + 2u, 1u, &consumed) == BH_MQTT_OK);
    assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_NEED_MORE);
    assert(bh_mqtt_stream_feed(&s, big.buf + 3u, big.len - 3u, &consumed) == BH_MQTT_OK);
    assert(consumed == big.len - 3u);
    assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_OK);
    assert(pkt.type == BH_MQTT_PACKET_PUBLISH && pkt.header_len == 3u &&
           pkt.remaining_length == 133u && pkt.len == 136u);
    bh_mqtt_publish_t decoded = {0};
    assert(bh_mqtt_decode_publish_qos0(pkt.data, pkt.len, &decoded) == BH_MQTT_OK);
    assert(decoded.payload_len == 130u && decoded.topic_len == 1u);

    /* Multiple packets delivered together and arbitrary chunk boundaries. */
    const uint8_t connack_bytes[] = {0x20u, 0x02u, 0x00u, 0x00u};
    const uint8_t pingresp_bytes[] = {0xD0u, 0x00u};
    pkt_t publish = make_publish("bharat/energy/meter01/telemetry", payload, 32u, false);
    uint8_t combined[TEST_BUF_CAP];
    size_t combined_len = 0u;
    memcpy(combined + combined_len, connack_bytes, sizeof(connack_bytes));
    combined_len += sizeof(connack_bytes);
    memcpy(combined + combined_len, pingresp_bytes, sizeof(pingresp_bytes));
    combined_len += sizeof(pingresp_bytes);
    memcpy(combined + combined_len, publish.buf, publish.len);
    combined_len += publish.len;

    assert(bh_mqtt_stream_reset(&s) == BH_MQTT_OK);
    const size_t chunks[] = {3u, 1u, 7u, 2u, 19u, 5u, 1000u};
    size_t pos = 0u;
    size_t got = 0u;
    const bh_mqtt_packet_type_t types[] = {
        BH_MQTT_PACKET_CONNACK, BH_MQTT_PACKET_PINGRESP, BH_MQTT_PACKET_PUBLISH,
    };
    while (pos < combined_len) {
        size_t chunk = chunks[got % (sizeof(chunks) / sizeof(chunks[0]))];
        if (chunk > combined_len - pos) {
            chunk = combined_len - pos;
        }
        assert(bh_mqtt_stream_feed(&s, combined + pos, chunk, &consumed) == BH_MQTT_OK);
        assert(consumed == chunk);
        pos += chunk;
        bh_mqtt_status_t st;
        while ((st = bh_mqtt_stream_next(&s, &pkt)) == BH_MQTT_OK) {
            assert(got < 3u && pkt.type == types[got]);
            got++;
        }
        assert(st == BH_MQTT_NEED_MORE);
    }
    assert(got == 3u && s.packets_parsed == 3u && s.bytes_consumed == combined_len);
}

static void test_buffer_capacity_and_consumed(void) {
    uint8_t guard_area[32u + 16u];
    memset(guard_area, 0xA5u, sizeof(guard_area));
    uint8_t *buf = guard_area + 8u;
    bh_mqtt_stream_t s;
    assert(bh_mqtt_stream_init(&s, buf, 32u, 32u) == BH_MQTT_OK);

    const uint8_t payload[] = "0123456789A";
    pkt_t pub = make_publish("t", payload, sizeof(payload) - 1u, false); /* total 16 */
    assert(pub.len == 16u);

    size_t consumed = 0u;
    assert(bh_mqtt_stream_feed(&s, pub.buf, pub.len, &consumed) == BH_MQTT_OK);
    assert(consumed == pub.len);
    /* Buffer has 16 free bytes. Feeding another 16-byte packet fits exactly. */
    assert(bh_mqtt_stream_feed(&s, pub.buf, pub.len, &consumed) == BH_MQTT_OK);
    assert(consumed == pub.len);
    /* Third packet does not fit: consumed reports 0 and error is explicit. */
    assert(bh_mqtt_stream_feed(&s, pub.buf, pub.len, &consumed) ==
           BH_MQTT_ERR_BUFFER_TOO_SMALL);
    assert(consumed == 0u);
    assert(s.tail == 32u);

    bh_mqtt_stream_packet_t pkt = {0};
    assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_OK);
    assert(pkt.len == pub.len);
    /* Compaction frees space for another feed and the second packet is intact. */
    assert(bh_mqtt_stream_feed(&s, pub.buf, pub.len, &consumed) == BH_MQTT_OK);
    assert(consumed == pub.len);
    assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_OK);
    assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_OK);
    assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_NEED_MORE);

    /* Guard bytes around the caller buffer were not modified. */
    for (size_t i = 0u; i < 8u; i++) {
        assert(guard_area[i] == 0xA5u);
        assert(guard_area[8u + 32u + i] == 0xA5u);
    }

    /* A buffer smaller than the configured maximum is rejected at init. */
    uint8_t small[16];
    assert(bh_mqtt_stream_init(&s, small, sizeof(small), 32u) == BH_MQTT_ERR_INVALID_ARG);

    /* Partial fit reports exactly how many bytes were accepted. */
    uint8_t tiny[20];
    assert(bh_mqtt_stream_init(&s, tiny, sizeof(tiny), sizeof(tiny)) == BH_MQTT_OK);
    assert(bh_mqtt_stream_feed(&s, pub.buf, pub.len, &consumed) == BH_MQTT_OK);
    assert(consumed == 16u);
    assert(bh_mqtt_stream_feed(&s, pub.buf, 8u, &consumed) == BH_MQTT_ERR_BUFFER_TOO_SMALL);
    assert(consumed == 4u && s.tail == 20u);
    assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_OK && pkt.len == 16u);
    assert(bh_mqtt_stream_feed(&s, pub.buf + 4u, pub.len - 4u, &consumed) == BH_MQTT_OK);
    assert(consumed == pub.len - 4u);
    assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_OK);
    assert(pkt.type == BH_MQTT_PACKET_PUBLISH);
}

static void test_malformed_and_recovery(void) {
    uint8_t buf[TEST_BUF_CAP];
    bh_mqtt_stream_t s;
    assert(bh_mqtt_stream_init(&s, buf, sizeof(buf), 64u) == BH_MQTT_OK);
    bh_mqtt_stream_packet_t pkt = {0};
    size_t consumed = 0u;

    const uint8_t pingresp_bytes[] = {0xD0u, 0x00u};
    const uint8_t valid_ping[] = {0xC0u, 0x00u};

    struct {
        const uint8_t *bytes;
        size_t len;
        bh_mqtt_status_t expected;
    } cases[] = {
        /* Invalid packet type 0 and 15. */
        {(const uint8_t[]){0x00u, 0x00u}, 2u, BH_MQTT_ERR_BAD_FRAME},
        {(const uint8_t[]){0xF0u, 0x00u}, 2u, BH_MQTT_ERR_BAD_FRAME},
        /* Reserved/invalid flags. */
        {(const uint8_t[]){0xC1u, 0x00u}, 2u, BH_MQTT_ERR_BAD_FRAME},
        {(const uint8_t[]){0xD1u, 0x00u}, 2u, BH_MQTT_ERR_BAD_FRAME},
        {(const uint8_t[]){0x36u, 0x00u}, 2u, BH_MQTT_ERR_BAD_FRAME}, /* QoS 3 */
        {(const uint8_t[]){0x38u, 0x00u}, 2u, BH_MQTT_ERR_BAD_FRAME}, /* DUP with QoS 0 */
        /* Malformed Remaining Length encodings. */
        {(const uint8_t[]){0xC0u, 0x80u, 0x00u}, 3u, BH_MQTT_ERR_BAD_REMAINING_LENGTH},
        {(const uint8_t[]){0xC0u, 0x80u, 0x80u, 0x80u, 0x80u, 0x01u}, 6u,
         BH_MQTT_ERR_BAD_REMAINING_LENGTH},
        /* Fixed packet lengths that are impossible for the type. */
        {(const uint8_t[]){0xD0u, 0x01u}, 2u, BH_MQTT_ERR_BAD_FRAME},
        {(const uint8_t[]){0x20u, 0x03u}, 2u, BH_MQTT_ERR_BAD_FRAME},
        {(const uint8_t[]){0x30u, 0x01u}, 2u, BH_MQTT_ERR_BAD_FRAME},
        /* Unsupported QoS 1 and 2 fail as soon as the header is present. */
        {(const uint8_t[]){0x32u, 0x05u}, 2u, BH_MQTT_ERR_UNSUPPORTED_QOS},
        {(const uint8_t[]){0x34u, 0x05u}, 2u, BH_MQTT_ERR_UNSUPPORTED_QOS},
        /* Unsupported packet types fail as soon as the header is present. */
        {(const uint8_t[]){0x90u, 0x03u}, 2u, BH_MQTT_ERR_UNSUPPORTED_PACKET},
        {(const uint8_t[]){0x40u, 0x02u}, 2u, BH_MQTT_ERR_UNSUPPORTED_PACKET},
    };

    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i++) {
        assert(bh_mqtt_stream_reset(&s) == BH_MQTT_OK);
        assert(bh_mqtt_stream_feed(&s, cases[i].bytes, cases[i].len, &consumed) == BH_MQTT_OK);
        assert(consumed == cases[i].len);
        assert(bh_mqtt_stream_next(&s, &pkt) == cases[i].expected);
        assert(s.fault == cases[i].expected && s.packets_rejected == 1u);
        assert(s.head == 0u && s.tail == 0u);
        /* Fault is latched until reset; feed reports zero consumed. */
        consumed = 999u;
        assert(bh_mqtt_stream_feed(&s, valid_ping, sizeof(valid_ping), &consumed) ==
               BH_MQTT_ERR_STREAM_FAULT);
        assert(consumed == 0u);
        assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_ERR_STREAM_FAULT);
        /* Reset recovers and a valid packet parses. */
        assert(bh_mqtt_stream_reset(&s) == BH_MQTT_OK);
        assert(s.fault == BH_MQTT_OK && s.packets_rejected == 0u);
        assert(bh_mqtt_stream_feed(&s, valid_ping, sizeof(valid_ping), &consumed) == BH_MQTT_OK);
        assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_OK);
        assert(pkt.type == BH_MQTT_PACKET_PINGREQ && pkt.len == 2u);
    }

    /* Configured maximum packet size rejects a huge declared length at the
     * header, without waiting for the body and without allocating. */
    assert(bh_mqtt_stream_init(&s, buf, sizeof(buf), 32u) == BH_MQTT_OK);
    const uint8_t oversize[] = {0x30u, 0x85u, 0x01u}; /* remaining 133, total 136 */
    assert(bh_mqtt_stream_feed(&s, oversize, sizeof(oversize), &consumed) == BH_MQTT_OK);
    assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_ERR_PACKET_TOO_LARGE);
    assert(s.fault == BH_MQTT_ERR_PACKET_TOO_LARGE);
    assert(bh_mqtt_stream_reset(&s) == BH_MQTT_OK);

    /* Truncated packet: waits, then reset discards partial bytes. */
    const uint8_t truncated[] = {0x30u, 0x07u, 0x00u, 0x03u, 'a'};
    assert(bh_mqtt_stream_feed(&s, truncated, sizeof(truncated), &consumed) == BH_MQTT_OK);
    assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_NEED_MORE);
    assert(bh_mqtt_stream_reset(&s) == BH_MQTT_OK);
    assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_NEED_MORE);
    assert(bh_mqtt_stream_feed(&s, pingresp_bytes, sizeof(pingresp_bytes), &consumed) ==
           BH_MQTT_OK);
    assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_OK);
    assert(pkt.type == BH_MQTT_PACKET_PINGRESP);

    /* Argument validation. */
    assert(bh_mqtt_stream_feed(NULL, valid_ping, 2u, &consumed) == BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_stream_feed(&s, NULL, 1u, &consumed) == BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_stream_feed(&s, NULL, 0u, &consumed) == BH_MQTT_OK);
    assert(bh_mqtt_stream_next(NULL, &pkt) == BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_stream_next(&s, NULL) == BH_MQTT_ERR_INVALID_ARG);
}

static uint32_t prng_next(uint32_t *state) {
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static void test_randomized_malformed_input(void) {
    uint8_t guard_area[32u + 16u];
    memset(guard_area, 0x5Au, sizeof(guard_area));
    uint8_t *buf = guard_area + 8u;
    bh_mqtt_stream_t s;
    assert(bh_mqtt_stream_init(&s, buf, 32u, 32u) == BH_MQTT_OK);

    uint32_t rng = 0x12345678u;
    uint8_t input[64];
    size_t total_fed = 0u;
    size_t total_errors = 0u;
    for (unsigned iter = 0u; iter < 5000u; iter++) {
        assert(bh_mqtt_stream_reset(&s) == BH_MQTT_OK);
        const size_t n = 1u + (prng_next(&rng) % sizeof(input));
        for (size_t i = 0u; i < n; i++) {
            input[i] = (uint8_t)(prng_next(&rng) & 0xFFu);
        }
        size_t pos = 0u;
        while (pos < n) {
            size_t chunk = 1u + (prng_next(&rng) % 8u);
            if (chunk > n - pos) {
                chunk = n - pos;
            }
            size_t consumed = 0u;
            const bh_mqtt_status_t feed_st =
                bh_mqtt_stream_feed(&s, input + pos, chunk, &consumed);
            assert(consumed <= chunk);
            total_fed += consumed;
            pos += consumed;
            if (feed_st == BH_MQTT_ERR_BUFFER_TOO_SMALL) {
                /* Drain or recover below. */
            } else {
                assert(feed_st == BH_MQTT_OK);
            }
            bh_mqtt_stream_packet_t pkt = {0};
            bh_mqtt_status_t st;
            while ((st = bh_mqtt_stream_next(&s, &pkt)) == BH_MQTT_OK) {
                assert(pkt.len >= 2u && pkt.len <= 32u);
                assert(pkt.data >= buf && pkt.data + pkt.len <= buf + 32u);
            }
            if (st != BH_MQTT_NEED_MORE) {
                assert(st < 0 && st != BH_MQTT_ERR_INVALID_ARG);
                total_errors++;
                break;
            }
            if (s.head == s.tail && s.head != 0u) {
                assert(s.head == 0u && s.tail == 0u);
            }
            if (feed_st == BH_MQTT_ERR_BUFFER_TOO_SMALL) {
                /* Buffer is full with a valid partial packet; reset to continue. */
                break;
            }
        }
        for (size_t i = 0u; i < 8u; i++) {
            assert(guard_area[i] == 0x5Au);
            assert(guard_area[8u + 32u + i] == 0x5Au);
        }
    }
    assert(total_fed > 0u && total_errors > 0u);
}

static void test_randomized_valid_roundtrip(void) {
    uint8_t buf[256];
    bh_mqtt_stream_t s;
    assert(bh_mqtt_stream_init(&s, buf, sizeof(buf), sizeof(buf)) == BH_MQTT_OK);
    uint32_t rng = 0xC0FFEE42u;
    for (unsigned iter = 0u; iter < 500u; iter++) {
        char topic[48];
        const size_t topic_len = 1u + (prng_next(&rng) % (sizeof(topic) - 1u));
        for (size_t i = 0u; i < topic_len; i++) {
            topic[i] = "abcdefghijklmnopqrstuvwxyz0123456789/"[prng_next(&rng) % 37u];
        }
        topic[topic_len] = '\0';
        uint8_t payload[160];
        const size_t payload_len = prng_next(&rng) % sizeof(payload);
        for (size_t i = 0u; i < payload_len; i++) {
            payload[i] = (uint8_t)(prng_next(&rng) & 0xFFu);
        }
        pkt_t packet = make_publish(topic, payload, payload_len, (iter & 1u) != 0u);
        assert(bh_mqtt_stream_reset(&s) == BH_MQTT_OK);
        size_t pos = 0u;
        bh_mqtt_stream_packet_t view = {0};
        bh_mqtt_status_t st = BH_MQTT_NEED_MORE;
        while (pos < packet.len) {
            size_t chunk = 1u + (prng_next(&rng) % 11u);
            if (chunk > packet.len - pos) {
                chunk = packet.len - pos;
            }
            size_t consumed = 0u;
            assert(bh_mqtt_stream_feed(&s, packet.buf + pos, chunk, &consumed) == BH_MQTT_OK);
            assert(consumed == chunk);
            pos += chunk;
            st = bh_mqtt_stream_next(&s, &view);
            if (st == BH_MQTT_OK) {
                assert(pos == packet.len);
            } else {
                assert(st == BH_MQTT_NEED_MORE);
            }
        }
        assert(st == BH_MQTT_OK && view.type == BH_MQTT_PACKET_PUBLISH);
        bh_mqtt_publish_t decoded = {0};
        assert(bh_mqtt_decode_publish_qos0(view.data, view.len, &decoded) == BH_MQTT_OK);
        assert(decoded.topic_len == topic_len && memcmp(decoded.topic, topic, topic_len) == 0);
        assert(decoded.payload_len == payload_len);
        if (payload_len > 0u) {
            assert(memcmp(decoded.payload, payload, payload_len) == 0);
        }
        assert(decoded.retain == (((iter & 1u) != 0u)));
        assert(bh_mqtt_stream_next(&s, &view) == BH_MQTT_NEED_MORE);
    }
}

static void test_max_configured_packet_size(void) {
    uint8_t buf[512];
    bh_mqtt_stream_t s;
    assert(bh_mqtt_stream_init(&s, buf, sizeof(buf), sizeof(buf)) == BH_MQTT_OK);

    uint8_t payload[506];
    for (size_t i = 0u; i < sizeof(payload); i++) {
        payload[i] = (uint8_t)(i & 0xFFu);
    }
    /* Remaining Length 509 -> 2 bytes; total packet = 3 + 509 = 512. */
    pkt_t maxpkt = make_publish("m", payload, sizeof(payload), false);
    assert(maxpkt.len == 512u);
    assert(maxpkt.buf[0] == 0x30u && maxpkt.buf[1] == 0xFDu && maxpkt.buf[2] == 0x03u);

    uint8_t too_small[512];
    bh_mqtt_publish_t pub = {
        .topic = "m", .topic_len = 1u, .payload = payload, .payload_len = sizeof(payload),
        .retain = false,
    };
    size_t enc_len = 0u;
    assert(bh_mqtt_encode_publish_qos0(&pub, too_small, sizeof(too_small) - 1u, &enc_len) ==
           BH_MQTT_ERR_BUFFER_TOO_SMALL);

    bh_mqtt_stream_packet_t pkt = {0};
    for (size_t i = 0u; i < maxpkt.len; i++) {
        size_t consumed = 0u;
        assert(bh_mqtt_stream_feed(&s, maxpkt.buf + i, 1u, &consumed) == BH_MQTT_OK);
        assert(consumed == 1u);
        const bh_mqtt_status_t st = bh_mqtt_stream_next(&s, &pkt);
        if (i + 1u < maxpkt.len) {
            assert(st == BH_MQTT_NEED_MORE);
        } else {
            assert(st == BH_MQTT_OK);
        }
    }
    assert(pkt.len == 512u && pkt.remaining_length == 509u && pkt.header_len == 3u);
    bh_mqtt_publish_t decoded = {0};
    assert(bh_mqtt_decode_publish_qos0(pkt.data, pkt.len, &decoded) == BH_MQTT_OK);
    assert(decoded.topic_len == 1u && decoded.payload_len == sizeof(payload));
    assert(memcmp(decoded.payload, payload, sizeof(payload)) == 0);
    assert(s.packets_parsed == 1u && s.bytes_consumed == 512u);
}

static void test_client_stream_mode(void) {
    uint8_t buf[64];
    bh_mqtt_stream_t s;
    assert(bh_mqtt_stream_init_mode(&s, buf, sizeof(buf), 64u,
                                    (bh_mqtt_stream_mode_t)7) == BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_stream_init_mode(&s, buf, sizeof(buf), 64u,
                                    BH_MQTT_STREAM_MODE_CLIENT) == BH_MQTT_OK);
    assert(s.mode == (uint8_t)BH_MQTT_STREAM_MODE_CLIENT);

    const uint8_t combined[] = {
        0x20u, 0x02u, 0x00u, 0x00u,
        0x40u, 0x02u, 0x00u, 0x2Au,
        0x40u, 0x02u, 0x00u, 0x2Bu,
    };
    size_t consumed = 0u;
    assert(bh_mqtt_stream_feed(&s, combined, sizeof(combined), &consumed) == BH_MQTT_OK);
    assert(consumed == sizeof(combined));
    bh_mqtt_stream_packet_t pkt = {0};
    assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_OK &&
           pkt.type == BH_MQTT_PACKET_CONNACK);
    assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_OK &&
           pkt.type == BH_MQTT_PACKET_PUBACK && pkt.len == 4u);
    uint16_t id = 0u;
    assert(bh_mqtt_decode_puback(pkt.data, pkt.len, &id) == BH_MQTT_OK && id == 0x002Au);
    assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_OK &&
           pkt.type == BH_MQTT_PACKET_PUBACK);
    assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_NEED_MORE);

    /* The default server mode still rejects PUBACK. */
    assert(bh_mqtt_stream_init(&s, buf, sizeof(buf), 64u) == BH_MQTT_OK);
    assert(s.mode == (uint8_t)BH_MQTT_STREAM_MODE_SERVER);
    const uint8_t puback[] = {0x40u, 0x02u, 0x00u, 0x01u};
    assert(bh_mqtt_stream_feed(&s, puback, sizeof(puback), &consumed) == BH_MQTT_OK);
    assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_ERR_UNSUPPORTED_PACKET);
    assert(s.fault == BH_MQTT_ERR_UNSUPPORTED_PACKET);

    /* Client mode accepts server PUBLISH QoS 0/1, SUBACK and UNSUBACK. */
    assert(bh_mqtt_stream_init_mode(&s, buf, sizeof(buf), 64u,
                                    BH_MQTT_STREAM_MODE_CLIENT) == BH_MQTT_OK);
    const uint8_t publish_qos0[] = {0x30u, 0x03u, 0x00u, 0x01u, 'a'};
    assert(bh_mqtt_stream_feed(&s, publish_qos0, sizeof(publish_qos0), &consumed) ==
           BH_MQTT_OK);
    assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_OK &&
           pkt.type == BH_MQTT_PACKET_PUBLISH && pkt.qos == 0u);
    assert(bh_mqtt_stream_reset(&s) == BH_MQTT_OK);
    const uint8_t publish_qos1[] = {0x32u, 0x05u, 0x00u, 0x01u, 'a', 0x00u, 0x01u};
    assert(bh_mqtt_stream_feed(&s, publish_qos1, sizeof(publish_qos1), &consumed) ==
           BH_MQTT_OK);
    assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_OK &&
           pkt.type == BH_MQTT_PACKET_PUBLISH && pkt.qos == 1u);
    assert(bh_mqtt_stream_reset(&s) == BH_MQTT_OK);
    const uint8_t suback[] = {0x90u, 0x03u, 0x00u, 0x07u, 0x01u};
    assert(bh_mqtt_stream_feed(&s, suback, sizeof(suback), &consumed) == BH_MQTT_OK);
    assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_OK &&
           pkt.type == BH_MQTT_PACKET_SUBACK);
    assert(bh_mqtt_stream_reset(&s) == BH_MQTT_OK);
    const uint8_t unsuback[] = {0xB0u, 0x02u, 0x00u, 0x07u};
    assert(bh_mqtt_stream_feed(&s, unsuback, sizeof(unsuback), &consumed) == BH_MQTT_OK);
    assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_OK &&
           pkt.type == BH_MQTT_PACKET_UNSUBACK);
    assert(bh_mqtt_stream_reset(&s) == BH_MQTT_OK);
    /* QoS 2 PUBLISH is rejected explicitly. */
    const uint8_t publish_qos2[] = {0x34u, 0x05u, 0x00u, 0x01u, 'a', 0x00u, 0x01u};
    assert(bh_mqtt_stream_feed(&s, publish_qos2, sizeof(publish_qos2), &consumed) ==
           BH_MQTT_OK);
    assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_ERR_UNSUPPORTED_QOS);
    assert(bh_mqtt_stream_reset(&s) == BH_MQTT_OK);
    const uint8_t connect_pkt[] = {0x10u, 0x00u};
    assert(bh_mqtt_stream_feed(&s, connect_pkt, sizeof(connect_pkt), &consumed) ==
           BH_MQTT_OK);
    assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_ERR_UNSUPPORTED_PACKET);
    assert(bh_mqtt_stream_reset(&s) == BH_MQTT_OK);
    const uint8_t bad_puback_len[] = {0x40u, 0x01u, 0x00u};
    assert(bh_mqtt_stream_feed(&s, bad_puback_len, sizeof(bad_puback_len), &consumed) ==
           BH_MQTT_OK);
    assert(bh_mqtt_stream_next(&s, &pkt) == BH_MQTT_ERR_BAD_FRAME);
}

static void test_peek_and_consume(void) {
    uint8_t buf[64];
    bh_mqtt_stream_t s;
    assert(bh_mqtt_stream_init(&s, buf, sizeof(buf), 64u) == BH_MQTT_OK);
    const uint8_t pkts[] = {
        0x30u, 0x03u, 0x00u, 0x01u, 'a',
        0x30u, 0x03u, 0x00u, 0x01u, 'b',
    };
    size_t consumed = 0u;
    assert(bh_mqtt_stream_feed(&s, pkts, sizeof(pkts), &consumed) == BH_MQTT_OK);
    bh_mqtt_stream_packet_t p1 = {0};
    bh_mqtt_stream_packet_t p2 = {0};
    assert(bh_mqtt_stream_peek(&s, &p1) == BH_MQTT_OK);
    assert(p1.len == 5u && p1.data[4] == 'a');
    assert(s.bytes_consumed == 0u && s.packets_parsed == 0u);
    /* Peeking again returns the same packet. */
    assert(bh_mqtt_stream_peek(&s, &p2) == BH_MQTT_OK);
    assert(p2.data == p1.data && p2.len == p1.len);
    assert(bh_mqtt_stream_consume(&s, &p1) == BH_MQTT_OK);
    assert(s.bytes_consumed == 5u && s.packets_parsed == 1u);
    assert(bh_mqtt_stream_consume(&s, &p1) == BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_stream_peek(&s, &p2) == BH_MQTT_OK && p2.data[4] == 'b');
    assert(bh_mqtt_stream_consume(&s, &p2) == BH_MQTT_OK);
    assert(bh_mqtt_stream_peek(&s, &p2) == BH_MQTT_NEED_MORE);
}

int main(void) {
    test_stream_init_and_reset();
    test_client_stream_mode();
    test_peek_and_consume();
    test_fragmentation_every_byte();
    test_fragmented_remaining_length_and_multiple_packets();
    test_buffer_capacity_and_consumed();
    test_malformed_and_recovery();
    test_randomized_malformed_input();
    test_randomized_valid_roundtrip();
    test_max_configured_packet_size();
    printf("PASS: test_mqtt_stream (fragmentation, combined packets, bounds, malformed input, recovery, randomized)\n");
    return 0;
}
