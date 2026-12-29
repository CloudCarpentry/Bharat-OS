#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bharat/stacks/mqtt/mqtt_client.h"

#define FAKE_BUF_CAP 4096u
#define CLIENT_BUF_CAP 1024u

typedef struct {
    uint64_t now_ms;
    bh_mqtt_io_status_t connect_status;
    bh_mqtt_io_status_t read_status;
    bh_mqtt_io_status_t write_status;
    size_t max_write;
    size_t max_read;
    bool write_stall;
    unsigned connect_calls;
    unsigned close_calls;
    unsigned write_calls;
    unsigned read_calls;
    uint8_t rx[FAKE_BUF_CAP];
    size_t rx_head;
    size_t rx_tail;
    uint8_t out[FAKE_BUF_CAP];
    size_t out_len;
} fake_transport_t;

typedef struct {
    fake_transport_t ft;
    bh_mqtt_transport_t transport;
    bh_mqtt_client_t client;
    uint8_t rx_buf[CLIENT_BUF_CAP];
    uint8_t tx_buf[CLIENT_BUF_CAP];
} test_client_t;

static bh_mqtt_io_status_t fake_connect(void *ctx) {
    fake_transport_t *f = (fake_transport_t *)ctx;
    f->connect_calls++;
    return f->connect_status;
}

static void fake_close(void *ctx) {
    fake_transport_t *f = (fake_transport_t *)ctx;
    f->close_calls++;
}

static bh_mqtt_io_status_t fake_write(void *ctx,
                                      const uint8_t *data,
                                      size_t len,
                                      size_t *written) {
    fake_transport_t *f = (fake_transport_t *)ctx;
    f->write_calls++;
    *written = 0u;
    if (f->write_status != BH_MQTT_IO_OK) {
        return f->write_status;
    }
    if (f->write_stall || len == 0u) {
        return BH_MQTT_IO_WOULD_BLOCK;
    }
    size_t take = len;
    if (f->max_write > 0u && take > f->max_write) {
        take = f->max_write;
    }
    if (f->out_len + take > sizeof(f->out)) {
        return BH_MQTT_IO_ERROR;
    }
    memcpy(f->out + f->out_len, data, take);
    f->out_len += take;
    *written = take;
    /* A capped write returns WOULD_BLOCK after making partial progress. */
    return (take < len) ? BH_MQTT_IO_WOULD_BLOCK : BH_MQTT_IO_OK;
}

static bh_mqtt_io_status_t fake_read(void *ctx,
                                     uint8_t *data,
                                     size_t cap,
                                     size_t *read_len) {
    fake_transport_t *f = (fake_transport_t *)ctx;
    f->read_calls++;
    *read_len = 0u;
    if (f->rx_head < f->rx_tail) {
        size_t take = f->rx_tail - f->rx_head;
        if (take > cap) {
            take = cap;
        }
        if (f->max_read > 0u && take > f->max_read) {
            take = f->max_read;
        }
        memcpy(data, f->rx + f->rx_head, take);
        f->rx_head += take;
        *read_len = take;
        return BH_MQTT_IO_OK;
    }
    if (f->read_status != BH_MQTT_IO_OK) {
        return f->read_status;
    }
    return BH_MQTT_IO_WOULD_BLOCK;
}

static uint64_t fake_now_ms(void *ctx) {
    return ((fake_transport_t *)ctx)->now_ms;
}

static void fake_push_rx(fake_transport_t *f, const uint8_t *data, size_t len) {
    if (f->rx_head == f->rx_tail) {
        f->rx_head = 0u;
        f->rx_tail = 0u;
    }
    assert(f->rx_tail + len <= sizeof(f->rx));
    memcpy(f->rx + f->rx_tail, data, len);
    f->rx_tail += len;
}

static void fake_push_puback(fake_transport_t *f, uint16_t packet_id) {
    const uint8_t ack[4] = {
        0x40u, 0x02u,
        (uint8_t)((packet_id >> 8) & 0xFFu),
        (uint8_t)(packet_id & 0xFFu),
    };
    fake_push_rx(f, ack, sizeof(ack));
}

static void wire_transport(test_client_t *tc) {
    tc->transport.ctx = &tc->ft;
    tc->transport.connect = fake_connect;
    tc->transport.close = fake_close;
    tc->transport.write = fake_write;
    tc->transport.read = fake_read;
    tc->transport.now_ms = fake_now_ms;
}

static void setup_client(test_client_t *tc,
                         uint16_t keep_alive_s,
                         uint32_t pingresp_timeout_ms,
                         uint8_t max_reconnect_attempts,
                         uint32_t reconnect_initial_ms,
                         uint32_t reconnect_max_ms,
                         uint8_t max_pending,
                         uint32_t max_packet_size,
                         size_t tx_cap,
                         uint16_t initial_packet_id) {
    memset(tc, 0, sizeof(*tc));
    tc->ft.connect_status = BH_MQTT_IO_OK;
    tc->ft.read_status = BH_MQTT_IO_WOULD_BLOCK;
    tc->ft.write_status = BH_MQTT_IO_OK;
    wire_transport(tc);

    const bh_mqtt_client_config_t cfg = {
        .transport = &tc->transport,
        .client_id = "bhclient01",
        .client_id_len = 10u,
        .keep_alive_s = keep_alive_s,
        .initial_packet_id = initial_packet_id,
        .max_packet_size = max_packet_size,
        .connect_timeout_ms = 1000u,
        .pingresp_timeout_ms = pingresp_timeout_ms,
        .reconnect_initial_ms = reconnect_initial_ms,
        .reconnect_max_ms = reconnect_max_ms,
        .max_reconnect_attempts = max_reconnect_attempts,
        .max_pending = max_pending,
        .rx_buffer = tc->rx_buf,
        .rx_cap = sizeof(tc->rx_buf),
        .tx_buffer = tc->tx_buf,
        .tx_cap = (tx_cap == 0u) ? sizeof(tc->tx_buf) : tx_cap,
    };
    assert(bh_mqtt_client_init(&tc->client, &cfg) == BH_MQTT_OK);
}

static void setup_default(test_client_t *tc) {
    setup_client(tc, 0u, 0u, 0u, 0u, 0u, 4u, 512u, 0u, 0u);
}

static size_t expected_connect_bytes(uint8_t *out, size_t out_cap, uint16_t keep_alive_s) {
    const bh_mqtt_connect_t conn = {
        .client_id = "bhclient01",
        .client_id_len = 10u,
        .keep_alive_s = keep_alive_s,
        .clean_session = true,
    };
    size_t len = 0u;
    assert(bh_mqtt_encode_connect(&conn, out, out_cap, &len) == BH_MQTT_OK);
    return len;
}

static void start_and_connect(test_client_t *tc) {
    const uint8_t connack[4] = {0x20u, 0x02u, 0x00u, 0x00u};
    assert(bh_mqtt_client_start(&tc->client) == BH_MQTT_OK);
    fake_push_rx(&tc->ft, connack, sizeof(connack));
    for (unsigned i = 0u; i < 500u; i++) {
        if (bh_mqtt_client_get_state(&tc->client) == BH_MQTT_CLIENT_CONNECTED) {
            tc->ft.out_len = 0u;
            return;
        }
        assert(bh_mqtt_client_step(&tc->client) == BH_MQTT_OK);
    }
    assert(!"client did not reach CONNECTED");
}

static void test_init_validation(void) {
    fake_transport_t ft;
    memset(&ft, 0, sizeof(ft));
    ft.connect_status = BH_MQTT_IO_OK;
    ft.read_status = BH_MQTT_IO_WOULD_BLOCK;
    ft.write_status = BH_MQTT_IO_OK;
    bh_mqtt_transport_t tr = {
        .ctx = &ft,
        .connect = fake_connect,
        .close = fake_close,
        .write = fake_write,
        .read = fake_read,
        .now_ms = fake_now_ms,
    };
    uint8_t rx[256];
    uint8_t tx[256];
    bh_mqtt_client_config_t cfg = {
        .transport = &tr,
        .client_id = "client1",
        .client_id_len = 7u,
        .keep_alive_s = 0u,
        .initial_packet_id = 0u,
        .max_packet_size = 128u,
        .connect_timeout_ms = 100u,
        .pingresp_timeout_ms = 0u,
        .reconnect_initial_ms = 0u,
        .reconnect_max_ms = 0u,
        .max_reconnect_attempts = 0u,
        .max_pending = 2u,
        .rx_buffer = rx,
        .rx_cap = sizeof(rx),
        .tx_buffer = tx,
        .tx_cap = sizeof(tx),
    };
    bh_mqtt_client_t c;

    assert(bh_mqtt_client_init(NULL, &cfg) == BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_client_init(&c, NULL) == BH_MQTT_ERR_INVALID_ARG);

    bh_mqtt_transport_t bad = tr;
    bad.now_ms = NULL;
    cfg.transport = &bad;
    assert(bh_mqtt_client_init(&c, &cfg) == BH_MQTT_ERR_INVALID_ARG);
    bad = tr;
    bad.connect = NULL;
    cfg.transport = &bad;
    assert(bh_mqtt_client_init(&c, &cfg) == BH_MQTT_ERR_INVALID_ARG);
    bad = tr;
    bad.write = NULL;
    cfg.transport = &bad;
    assert(bh_mqtt_client_init(&c, &cfg) == BH_MQTT_ERR_INVALID_ARG);
    bad = tr;
    bad.read = NULL;
    cfg.transport = &bad;
    assert(bh_mqtt_client_init(&c, &cfg) == BH_MQTT_ERR_INVALID_ARG);
    cfg.transport = &tr;

    cfg.client_id = "bad_id";
    cfg.client_id_len = 6u;
    assert(bh_mqtt_client_init(&c, &cfg) == BH_MQTT_ERR_INVALID_CLIENT_ID);
    cfg.client_id = "";
    cfg.client_id_len = 0u;
    assert(bh_mqtt_client_init(&c, &cfg) == BH_MQTT_ERR_INVALID_CLIENT_ID);
    cfg.client_id = "abcdefghijklmnopqrstuvwx";
    cfg.client_id_len = 24u;
    assert(bh_mqtt_client_init(&c, &cfg) == BH_MQTT_ERR_INVALID_CLIENT_ID);
    cfg.client_id = "client1";
    cfg.client_id_len = 7u;

    cfg.max_packet_size = 4u;
    assert(bh_mqtt_client_init(&c, &cfg) == BH_MQTT_ERR_INVALID_ARG);
    cfg.max_packet_size = 128u;
    cfg.rx_cap = 64u;
    assert(bh_mqtt_client_init(&c, &cfg) == BH_MQTT_ERR_INVALID_ARG);
    cfg.rx_cap = sizeof(rx);
    cfg.tx_cap = 5u;
    cfg.max_packet_size = 5u;
    assert(bh_mqtt_client_init(&c, &cfg) == BH_MQTT_ERR_BUFFER_TOO_SMALL);
    cfg.tx_cap = sizeof(tx);
    cfg.max_packet_size = 128u;

    cfg.keep_alive_s = 5u;
    cfg.pingresp_timeout_ms = 0u;
    assert(bh_mqtt_client_init(&c, &cfg) == BH_MQTT_ERR_INVALID_ARG);
    cfg.keep_alive_s = 0u;

    cfg.max_pending = 0u;
    assert(bh_mqtt_client_init(&c, &cfg) == BH_MQTT_ERR_INVALID_ARG);
    cfg.max_pending = (uint8_t)(BH_MQTT_CLIENT_MAX_PENDING + 1u);
    assert(bh_mqtt_client_init(&c, &cfg) == BH_MQTT_ERR_INVALID_ARG);
    cfg.max_pending = 2u;

    cfg.max_reconnect_attempts = 1u;
    cfg.reconnect_initial_ms = 0u;
    cfg.reconnect_max_ms = 10u;
    assert(bh_mqtt_client_init(&c, &cfg) == BH_MQTT_ERR_INVALID_ARG);
    cfg.reconnect_initial_ms = 10u;
    cfg.reconnect_max_ms = 5u;
    assert(bh_mqtt_client_init(&c, &cfg) == BH_MQTT_ERR_INVALID_ARG);
    cfg.max_reconnect_attempts = 0u;
    cfg.reconnect_initial_ms = 0u;
    cfg.reconnect_max_ms = 0u;

    assert(bh_mqtt_client_init(&c, &cfg) == BH_MQTT_OK);
    assert(bh_mqtt_client_get_state(&c) == BH_MQTT_CLIENT_DISCONNECTED);
    assert(bh_mqtt_client_get_last_error(&c) == BH_MQTT_OK);
    assert(c.next_packet_id == 1u);
    assert(bh_mqtt_client_get_state(NULL) == BH_MQTT_CLIENT_FAULTED);
    assert(bh_mqtt_client_get_last_error(NULL) == BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_client_step(NULL) == BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_client_start(NULL) == BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_client_reset(NULL) == BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_client_disconnect(NULL) == BH_MQTT_ERR_INVALID_ARG);
}

static void test_connect_success_and_graceful_disconnect(void) {
    test_client_t tc;
    setup_client(&tc, 30u, 5000u, 0u, 0u, 0u, 2u, 512u, 0u, 0u);
    uint8_t expected[64];
    const size_t expected_len = expected_connect_bytes(expected, sizeof(expected), 30u);

    assert(bh_mqtt_client_start(&tc.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_CONNECTING);
    assert(bh_mqtt_client_start(&tc.client) == BH_MQTT_ERR_INVALID_STATE);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(tc.ft.connect_calls == 1u);
    assert(tc.ft.out_len == expected_len);
    assert(memcmp(tc.ft.out, expected, expected_len) == 0);

    /* Fragmented CONNACK: one byte per step. */
    const uint8_t connack[4] = {0x20u, 0x02u, 0x00u, 0x00u};
    for (size_t i = 0u; i < sizeof(connack); i++) {
        fake_push_rx(&tc.ft, connack + i, 1u);
        assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
        if (i + 1u < sizeof(connack)) {
            assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_CONNECTING);
        } else {
            assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_CONNECTED);
        }
    }
    assert(bh_mqtt_client_get_last_error(&tc.client) == BH_MQTT_OK);

    /* Graceful DISCONNECT is flushed, then the transport is closed. */
    tc.ft.out_len = 0u;
    assert(bh_mqtt_client_disconnect(&tc.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_DISCONNECTING);
    assert(bh_mqtt_client_disconnect(&tc.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(tc.ft.out_len == 2u && tc.ft.out[0] == 0xE0u && tc.ft.out[1] == 0x00u);
    assert(tc.ft.close_calls == 1u);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_DISCONNECTED);
    assert(bh_mqtt_client_disconnect(&tc.client) == BH_MQTT_OK);
}

static void test_connect_rejected_and_session_rules(void) {
    test_client_t tc;
    setup_client(&tc, 0u, 0u, 0u, 0u, 0u, 2u, 512u, 0u, 0u);
    assert(bh_mqtt_client_start(&tc.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    const uint8_t rejected[4] = {0x20u, 0x02u, 0x00u, 0x05u};
    fake_push_rx(&tc.ft, rejected, sizeof(rejected));
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_ERR_CONNACK_REJECTED);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_FAULTED);
    assert(bh_mqtt_client_get_last_error(&tc.client) == BH_MQTT_ERR_CONNACK_REJECTED);
    assert(tc.ft.close_calls == 1u);
    assert(tc.ft.connect_calls == 1u);
    assert(bh_mqtt_client_disconnect(&tc.client) == BH_MQTT_ERR_INVALID_STATE);

    /* CONNECT requests a clean session, so session_present = 1 is invalid. */
    setup_client(&tc, 0u, 0u, 0u, 0u, 0u, 2u, 512u, 0u, 0u);
    assert(bh_mqtt_client_start(&tc.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    const uint8_t session_present[4] = {0x20u, 0x02u, 0x01u, 0x00u};
    fake_push_rx(&tc.ft, session_present, sizeof(session_present));
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_ERR_BAD_FRAME);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_FAULTED);
    assert(bh_mqtt_client_get_last_error(&tc.client) == BH_MQTT_ERR_BAD_FRAME);
}

static void test_connect_timeouts(void) {
    test_client_t tc;
    setup_default(&tc);
    tc.ft.connect_status = BH_MQTT_IO_WOULD_BLOCK;
    assert(bh_mqtt_client_start(&tc.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_CONNECTING);
    tc.ft.now_ms = 999u;
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_CONNECTING);
    tc.ft.now_ms = 1000u;
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_ERR_TIMEOUT);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_FAULTED);
    assert(bh_mqtt_client_get_last_error(&tc.client) == BH_MQTT_ERR_TIMEOUT);

    /* CONNECT sent but no CONNACK before the deadline. */
    setup_default(&tc);
    assert(bh_mqtt_client_start(&tc.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_CONNECTING);
    tc.ft.now_ms = 1000u;
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_ERR_TIMEOUT);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_FAULTED);
    assert(bh_mqtt_client_get_last_error(&tc.client) == BH_MQTT_ERR_TIMEOUT);
}

static void test_qos0_publish_and_partial_writes(void) {
    test_client_t tc;
    setup_default(&tc);
    const bh_mqtt_publish_t pub = {
        .topic = "a/b",
        .topic_len = 3u,
        .payload = (const uint8_t *)"hi",
        .payload_len = 2u,
        .retain = false,
    };
    assert(bh_mqtt_client_publish_qos0(&tc.client, &pub) == BH_MQTT_ERR_INVALID_STATE);
    uint16_t id = 0u;
    assert(bh_mqtt_client_publish_qos1(&tc.client, &pub, &id) == BH_MQTT_ERR_INVALID_STATE);

    tc.ft.max_write = 1u;
    start_and_connect(&tc);

    const uint8_t expected[] = {0x30u, 0x07u, 0x00u, 0x03u, 'a', '/', 'b', 'h', 'i'};
    assert(bh_mqtt_client_publish_qos0(&tc.client, &pub) == BH_MQTT_OK);
    for (size_t i = 0u; i < sizeof(expected); i++) {
        assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
        assert(tc.ft.out_len == i + 1u);
    }
    assert(memcmp(tc.ft.out, expected, sizeof(expected)) == 0);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_CONNECTED);

    /* Transport backpressure: no bytes are lost and the write completes. */
    tc.ft.max_write = 0u;
    tc.ft.out_len = 0u;
    tc.ft.write_stall = true;
    assert(bh_mqtt_client_publish_qos0(&tc.client, &pub) == BH_MQTT_OK);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(tc.ft.out_len == 0u);
    tc.ft.write_stall = false;
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(tc.ft.out_len == sizeof(expected));
    assert(memcmp(tc.ft.out, expected, sizeof(expected)) == 0);

    assert(bh_mqtt_client_publish_qos0(NULL, &pub) == BH_MQTT_ERR_INVALID_ARG);
    assert(bh_mqtt_client_publish_qos0(&tc.client, NULL) == BH_MQTT_ERR_INVALID_ARG);
}

static void test_qos1_acknowledgement_and_fragmented_puback(void) {
    test_client_t tc;
    setup_default(&tc);
    start_and_connect(&tc);

    const bh_mqtt_publish_t pub = {
        .topic = "t",
        .topic_len = 1u,
        .payload = (const uint8_t *)"x",
        .payload_len = 1u,
        .retain = false,
    };
    uint16_t id = 0u;
    assert(bh_mqtt_client_publish_qos1(&tc.client, &pub, &id) == BH_MQTT_OK);
    assert(id == 1u);
    bh_mqtt_delivery_state_t dstate = BH_MQTT_DELIVERY_FAILED;
    assert(bh_mqtt_client_delivery_state(&tc.client, id, &dstate) == BH_MQTT_OK);
    assert(dstate == BH_MQTT_DELIVERY_PENDING);
    assert(bh_mqtt_client_delivery_release(&tc.client, id) == BH_MQTT_ERR_INVALID_STATE);

    const uint8_t expected[] = {0x32u, 0x06u, 0x00u, 0x01u, 't', 0x00u, 0x01u, 'x'};
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(tc.ft.out_len == sizeof(expected));
    assert(memcmp(tc.ft.out, expected, sizeof(expected)) == 0);

    const uint8_t ack[4] = {0x40u, 0x02u, 0x00u, 0x01u};
    for (size_t i = 0u; i < sizeof(ack); i++) {
        fake_push_rx(&tc.ft, ack + i, 1u);
        assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
        assert(bh_mqtt_client_delivery_state(&tc.client, id, &dstate) == BH_MQTT_OK);
        if (i + 1u < sizeof(ack)) {
            assert(dstate == BH_MQTT_DELIVERY_PENDING);
        } else {
            assert(dstate == BH_MQTT_DELIVERY_ACKNOWLEDGED);
        }
    }
    uint16_t pending = 99u, acked = 0u, failed = 99u, uncertain = 99u;
    assert(bh_mqtt_client_delivery_counts(&tc.client, &pending, &acked, &failed, &uncertain) ==
           BH_MQTT_OK);
    assert(pending == 0u && acked == 1u && failed == 0u && uncertain == 0u);
    assert(bh_mqtt_client_delivery_release(&tc.client, id) == BH_MQTT_OK);
    assert(bh_mqtt_client_delivery_state(&tc.client, id, &dstate) == BH_MQTT_ERR_NOT_FOUND);
    assert(bh_mqtt_client_delivery_release(&tc.client, id) == BH_MQTT_ERR_NOT_FOUND);

    /* RETAIN sets the low flag bit with QoS 1, and the next ID is 2. */
    tc.ft.out_len = 0u;
    const bh_mqtt_publish_t retained = {
        .topic = "t",
        .topic_len = 1u,
        .payload = (const uint8_t *)"x",
        .payload_len = 1u,
        .retain = true,
    };
    assert(bh_mqtt_client_publish_qos1(&tc.client, &retained, &id) == BH_MQTT_OK);
    assert(id == 2u);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(tc.ft.out_len == sizeof(expected));
    assert(tc.ft.out[0] == 0x33u && tc.ft.out[5] == 0x00u && tc.ft.out[6] == 0x02u);
    fake_push_puback(&tc.ft, id);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_delivery_state(&tc.client, id, &dstate) == BH_MQTT_OK);
    assert(dstate == BH_MQTT_DELIVERY_ACKNOWLEDGED);
    assert(bh_mqtt_client_delivery_release(&tc.client, id) == BH_MQTT_OK);
}

static void test_invalid_duplicate_unexpected_puback(void) {
    test_client_t tc;
    setup_default(&tc);
    start_and_connect(&tc);

    const bh_mqtt_publish_t pub = {
        .topic = "t",
        .topic_len = 1u,
        .payload = (const uint8_t *)"x",
        .payload_len = 1u,
        .retain = false,
    };
    uint16_t id = 0u;
    assert(bh_mqtt_client_publish_qos1(&tc.client, &pub, &id) == BH_MQTT_OK);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    fake_push_puback(&tc.ft, id);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    bh_mqtt_delivery_state_t dstate = BH_MQTT_DELIVERY_PENDING;
    assert(bh_mqtt_client_delivery_state(&tc.client, id, &dstate) == BH_MQTT_OK);
    assert(dstate == BH_MQTT_DELIVERY_ACKNOWLEDGED);

    /* Duplicate PUBACK for an already acknowledged packet id. */
    fake_push_puback(&tc.ft, id);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_ERR_UNEXPECTED_PUBACK);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_FAULTED);
    assert(bh_mqtt_client_get_last_error(&tc.client) == BH_MQTT_ERR_UNEXPECTED_PUBACK);

    /* Unknown packet id. */
    setup_default(&tc);
    start_and_connect(&tc);
    fake_push_puback(&tc.ft, 0x1234u);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_ERR_UNEXPECTED_PUBACK);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_FAULTED);

    /* Packet id 0 is malformed, not an unknown id. */
    setup_default(&tc);
    start_and_connect(&tc);
    const uint8_t zero_id[4] = {0x40u, 0x02u, 0x00u, 0x00u};
    fake_push_rx(&tc.ft, zero_id, sizeof(zero_id));
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_ERR_BAD_FRAME);
    assert(bh_mqtt_client_get_last_error(&tc.client) == BH_MQTT_ERR_BAD_FRAME);

    /* Bad remaining length and reserved fixed-header flags. */
    setup_default(&tc);
    start_and_connect(&tc);
    const uint8_t bad_len[3] = {0x40u, 0x01u, 0x00u};
    fake_push_rx(&tc.ft, bad_len, sizeof(bad_len));
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_ERR_BAD_FRAME);

    setup_default(&tc);
    start_and_connect(&tc);
    const uint8_t bad_flags[4] = {0x41u, 0x02u, 0x00u, 0x01u};
    fake_push_rx(&tc.ft, bad_flags, sizeof(bad_flags));
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_ERR_BAD_FRAME);

    /* PUBACK before CONNACK is an unexpected packet. */
    setup_default(&tc);
    assert(bh_mqtt_client_start(&tc.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    fake_push_puback(&tc.ft, 1u);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_ERR_UNEXPECTED_PACKET);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_FAULTED);
    assert(bh_mqtt_client_get_last_error(&tc.client) == BH_MQTT_ERR_UNEXPECTED_PACKET);
}

static void test_pending_and_tx_capacity(void) {
    test_client_t tc;
    setup_client(&tc, 0u, 0u, 0u, 0u, 0u, 2u, 512u, 0u, 0u);
    start_and_connect(&tc);

    const uint8_t payload[] = {'x'};
    const bh_mqtt_publish_t pub = {
        .topic = "t",
        .topic_len = 1u,
        .payload = payload,
        .payload_len = 1u,
        .retain = false,
    };
    const bh_mqtt_publish_t bad_pub = {
        .topic = "a/+",
        .topic_len = 3u,
        .payload = payload,
        .payload_len = 1u,
        .retain = false,
    };
    uint16_t id = 0u;
    assert(bh_mqtt_client_publish_qos1(&tc.client, &bad_pub, &id) == BH_MQTT_ERR_INVALID_TOPIC);

    uint16_t id1 = 0u, id2 = 0u, id3 = 0u;
    assert(bh_mqtt_client_publish_qos1(&tc.client, &pub, &id1) == BH_MQTT_OK);
    assert(id1 == 1u); /* failed validation did not consume an id */
    assert(bh_mqtt_client_publish_qos1(&tc.client, &pub, &id2) == BH_MQTT_OK);
    assert(id2 == 2u);
    assert(bh_mqtt_client_publish_qos1(&tc.client, &pub, &id3) == BH_MQTT_ERR_EXHAUSTED);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(tc.ft.out_len == 16u); /* two 8-byte packets */

    fake_push_puback(&tc.ft, id1);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    bh_mqtt_delivery_state_t dstate = BH_MQTT_DELIVERY_PENDING;
    assert(bh_mqtt_client_delivery_state(&tc.client, id1, &dstate) == BH_MQTT_OK);
    assert(dstate == BH_MQTT_DELIVERY_ACKNOWLEDGED);
    assert(bh_mqtt_client_delivery_release(&tc.client, id1) == BH_MQTT_OK);
    assert(bh_mqtt_client_publish_qos1(&tc.client, &pub, &id3) == BH_MQTT_OK);
    assert(id3 == 3u);

    /* TX buffer capacity: two 57-byte packets fit in 128 bytes, the third not. */
    setup_client(&tc, 0u, 0u, 0u, 0u, 0u, 8u, 64u, 128u, 0u);
    start_and_connect(&tc);
    uint8_t big_payload[70];
    for (size_t i = 0u; i < sizeof(big_payload); i++) {
        big_payload[i] = (uint8_t)(0xA0u + i);
    }
    const bh_mqtt_publish_t big = {
        .topic = "t",
        .topic_len = 1u,
        .payload = big_payload,
        .payload_len = 50u,
        .retain = false,
    };
    uint16_t bid1 = 0u, bid2 = 0u, bid3 = 0u, bid4 = 0u;
    assert(bh_mqtt_client_publish_qos1(&tc.client, &big, &bid1) == BH_MQTT_OK);
    assert(bh_mqtt_client_publish_qos1(&tc.client, &big, &bid2) == BH_MQTT_OK);
    assert(bh_mqtt_client_publish_qos1(&tc.client, &big, &bid3) ==
           BH_MQTT_ERR_BUFFER_TOO_SMALL);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(tc.ft.out_len == 114u);
    const bh_mqtt_publish_t too_large = {
        .topic = "t",
        .topic_len = 1u,
        .payload = big_payload,
        .payload_len = 70u,
        .retain = false,
    };
    assert(bh_mqtt_client_publish_qos1(&tc.client, &too_large, &bid4) ==
           BH_MQTT_ERR_PACKET_TOO_LARGE);
    assert(bh_mqtt_client_publish_qos0(&tc.client, &too_large) ==
           BH_MQTT_ERR_PACKET_TOO_LARGE);
    assert(bh_mqtt_client_publish_qos1(&tc.client, &big, &bid3) == BH_MQTT_OK);
    assert(bid3 == 3u);
    assert(bid4 == 0u);
}

static void test_packet_id_rollover_and_collision(void) {
    test_client_t tc;
    setup_client(&tc, 0u, 0u, 0u, 0u, 0u, 3u, 512u, 0u, 65535u);
    start_and_connect(&tc);

    const uint8_t payload[] = {'x'};
    const bh_mqtt_publish_t pub = {
        .topic = "t",
        .topic_len = 1u,
        .payload = payload,
        .payload_len = 1u,
        .retain = false,
    };
    uint16_t a = 0u, b = 0u, c = 0u, d = 0u;
    assert(bh_mqtt_client_publish_qos1(&tc.client, &pub, &a) == BH_MQTT_OK);
    assert(a == 65535u);
    assert(bh_mqtt_client_publish_qos1(&tc.client, &pub, &b) == BH_MQTT_OK);
    assert(b == 1u);
    assert(bh_mqtt_client_publish_qos1(&tc.client, &pub, &c) == BH_MQTT_OK);
    assert(c == 2u);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    const uint8_t acks[12] = {
        0x40u, 0x02u, 0xFFu, 0xFFu,
        0x40u, 0x02u, 0x00u, 0x01u,
        0x40u, 0x02u, 0x00u, 0x02u,
    };
    fake_push_rx(&tc.ft, acks, sizeof(acks));
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    bh_mqtt_delivery_state_t dstate = BH_MQTT_DELIVERY_PENDING;
    assert(bh_mqtt_client_delivery_state(&tc.client, a, &dstate) == BH_MQTT_OK &&
           dstate == BH_MQTT_DELIVERY_ACKNOWLEDGED);
    assert(bh_mqtt_client_delivery_state(&tc.client, b, &dstate) == BH_MQTT_OK &&
           dstate == BH_MQTT_DELIVERY_ACKNOWLEDGED);
    assert(bh_mqtt_client_delivery_state(&tc.client, c, &dstate) == BH_MQTT_OK &&
           dstate == BH_MQTT_DELIVERY_ACKNOWLEDGED);
    assert(bh_mqtt_client_delivery_release(&tc.client, a) == BH_MQTT_OK);
    assert(bh_mqtt_client_delivery_release(&tc.client, b) == BH_MQTT_OK);
    assert(bh_mqtt_client_delivery_release(&tc.client, c) == BH_MQTT_OK);
    assert(bh_mqtt_client_publish_qos1(&tc.client, &pub, &d) == BH_MQTT_OK);
    assert(d == 3u);

    /* Collision prevention at rollover: keep id 1 pending, allocate the rest
     * of the 16-bit space, and verify the wrap skips the live id 1. */
    setup_client(&tc, 0u, 0u, 0u, 0u, 0u, 2u, 64u, 128u, 1u);
    start_and_connect(&tc);
    uint16_t live = 0u;
    assert(bh_mqtt_client_publish_qos1(&tc.client, &pub, &live) == BH_MQTT_OK);
    assert(live == 1u);
    for (uint32_t expected_id = 2u; expected_id <= BH_MQTT_PACKET_ID_MAX; expected_id++) {
        uint16_t id = 0u;
        assert(bh_mqtt_client_publish_qos1(&tc.client, &pub, &id) == BH_MQTT_OK);
        assert(id == (uint16_t)expected_id);
        assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
        assert(bh_mqtt_client_delivery_state(&tc.client, id, &dstate) == BH_MQTT_OK &&
               dstate == BH_MQTT_DELIVERY_PENDING);
        fake_push_puback(&tc.ft, id);
        assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
        assert(bh_mqtt_client_delivery_state(&tc.client, id, &dstate) == BH_MQTT_OK &&
               dstate == BH_MQTT_DELIVERY_ACKNOWLEDGED);
        assert(bh_mqtt_client_delivery_release(&tc.client, id) == BH_MQTT_OK);
        tc.ft.out_len = 0u;
    }
    assert(bh_mqtt_client_delivery_state(&tc.client, live, &dstate) == BH_MQTT_OK &&
           dstate == BH_MQTT_DELIVERY_PENDING);
    uint16_t after_wrap = 0u;
    assert(bh_mqtt_client_publish_qos1(&tc.client, &pub, &after_wrap) == BH_MQTT_OK);
    assert(after_wrap == 2u); /* id 1 is still in use and was skipped */
}

static void test_keepalive_and_pingresp_timeout(void) {
    test_client_t tc;
    setup_client(&tc, 1u, 500u, 0u, 0u, 0u, 2u, 512u, 0u, 0u);
    start_and_connect(&tc);

    tc.ft.now_ms = 999u;
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(tc.ft.out_len == 0u);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_CONNECTED);

    tc.ft.now_ms = 1000u;
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(tc.ft.out_len == 2u && tc.ft.out[0] == 0xC0u && tc.ft.out[1] == 0x00u);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_CONNECTED);

    tc.ft.now_ms = 1499u;
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_CONNECTED);

    const uint8_t pingresp[2] = {0xD0u, 0x00u};
    fake_push_rx(&tc.ft, pingresp, 1u);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_CONNECTED);
    fake_push_rx(&tc.ft, pingresp + 1u, 1u);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_CONNECTED);

    tc.ft.out_len = 0u;
    tc.ft.now_ms = 2000u;
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(tc.ft.out_len == 2u); /* second PINGREQ after another keepalive */
    tc.ft.now_ms = 2500u;
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_ERR_TIMEOUT);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_FAULTED);
    assert(bh_mqtt_client_get_last_error(&tc.client) == BH_MQTT_ERR_TIMEOUT);
    assert(tc.ft.close_calls == 1u);

    /* Other outbound traffic delays PINGREQ. */
    setup_client(&tc, 1u, 500u, 0u, 0u, 0u, 2u, 512u, 0u, 0u);
    start_and_connect(&tc);
    const bh_mqtt_publish_t pub = {
        .topic = "t",
        .topic_len = 1u,
        .payload = (const uint8_t *)"x",
        .payload_len = 1u,
        .retain = false,
    };
    tc.ft.now_ms = 900u;
    assert(bh_mqtt_client_publish_qos0(&tc.client, &pub) == BH_MQTT_OK);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    tc.ft.out_len = 0u;
    tc.ft.now_ms = 1000u;
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(tc.ft.out_len == 0u);
    tc.ft.now_ms = 1900u;
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(tc.ft.out_len == 2u);

    /* Unsolicited PINGRESP is a protocol error. */
    setup_default(&tc);
    start_and_connect(&tc);
    fake_push_rx(&tc.ft, pingresp, sizeof(pingresp));
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_ERR_UNEXPECTED_PACKET);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_FAULTED);

    /* keep_alive_s = 0 disables keepalive. */
    setup_default(&tc);
    start_and_connect(&tc);
    tc.ft.now_ms = 1000000000u;
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(tc.ft.out_len == 0u);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_CONNECTED);
}

static void test_connection_failure_during_transmission(void) {
    test_client_t tc;
    setup_client(&tc, 0u, 0u, 0u, 0u, 0u, 2u, 512u, 0u, 0u);
    tc.ft.max_write = 1u;
    start_and_connect(&tc);

    const bh_mqtt_publish_t pub = {
        .topic = "t",
        .topic_len = 1u,
        .payload = (const uint8_t *)"x",
        .payload_len = 1u,
        .retain = false,
    };
    uint16_t id = 0u;
    assert(bh_mqtt_client_publish_qos1(&tc.client, &pub, &id) == BH_MQTT_OK);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(tc.ft.out_len == 1u); /* partial PUBLISH */

    tc.ft.write_status = BH_MQTT_IO_ERROR;
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_ERR_TRANSPORT);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_FAULTED);
    assert(bh_mqtt_client_get_last_error(&tc.client) == BH_MQTT_ERR_TRANSPORT);
    bh_mqtt_delivery_state_t dstate = BH_MQTT_DELIVERY_PENDING;
    assert(bh_mqtt_client_delivery_state(&tc.client, id, &dstate) == BH_MQTT_OK);
    assert(dstate == BH_MQTT_DELIVERY_FAILED); /* incomplete packet never sent */
    assert(tc.ft.close_calls == 1u);
    assert(tc.ft.connect_calls == 1u); /* reconnect disabled */

    /* Fully transmitted PUBLISH, no PUBACK, then connection loss = UNCERTAIN. */
    setup_default(&tc);
    start_and_connect(&tc);
    assert(bh_mqtt_client_publish_qos1(&tc.client, &pub, &id) == BH_MQTT_OK);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(tc.ft.out_len == 8u);
    tc.ft.out_len = 0u;
    tc.ft.read_status = BH_MQTT_IO_CLOSED;
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_ERR_TRANSPORT);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_FAULTED);
    assert(bh_mqtt_client_get_last_error(&tc.client) == BH_MQTT_ERR_TRANSPORT);
    assert(bh_mqtt_client_delivery_state(&tc.client, id, &dstate) == BH_MQTT_OK);
    assert(dstate == BH_MQTT_DELIVERY_UNCERTAIN);
    assert(tc.ft.out_len == 0u); /* no automatic retransmission */
    uint16_t pending = 0u, acked = 0u, failed = 0u, uncertain = 0u;
    assert(bh_mqtt_client_delivery_counts(&tc.client, &pending, &acked, &failed, &uncertain) ==
           BH_MQTT_OK);
    assert(pending == 0u && acked == 0u && failed == 0u && uncertain == 1u);
}

static void test_reconnect_policy_and_recovery(void) {
    test_client_t tc;
    setup_client(&tc, 0u, 0u, 2u, 100u, 200u, 2u, 512u, 0u, 0u);
    start_and_connect(&tc);

    const bh_mqtt_publish_t pub = {
        .topic = "t",
        .topic_len = 1u,
        .payload = (const uint8_t *)"x",
        .payload_len = 1u,
        .retain = false,
    };
    uint16_t id = 0u;
    assert(bh_mqtt_client_publish_qos1(&tc.client, &pub, &id) == BH_MQTT_OK);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    tc.ft.out_len = 0u;

    /* Loss with a fully transmitted but unacknowledged packet. */
    tc.ft.read_status = BH_MQTT_IO_CLOSED;
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_DISCONNECTED);
    assert(bh_mqtt_client_get_last_error(&tc.client) == BH_MQTT_ERR_TRANSPORT);
    assert(tc.ft.connect_calls == 1u);
    bh_mqtt_delivery_state_t dstate = BH_MQTT_DELIVERY_PENDING;
    assert(bh_mqtt_client_delivery_state(&tc.client, id, &dstate) == BH_MQTT_OK);
    assert(dstate == BH_MQTT_DELIVERY_UNCERTAIN);
    assert(tc.ft.out_len == 0u);

    tc.ft.read_status = BH_MQTT_IO_WOULD_BLOCK;
    tc.ft.now_ms = 99u;
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(tc.ft.connect_calls == 1u);

    /* First reconnect attempt fails; delay doubles to 200 ms. */
    tc.ft.now_ms = 100u;
    tc.ft.connect_status = BH_MQTT_IO_ERROR;
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(tc.ft.connect_calls == 2u);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_DISCONNECTED);
    assert(bh_mqtt_client_get_last_error(&tc.client) == BH_MQTT_ERR_TRANSPORT);

    tc.ft.now_ms = 299u;
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(tc.ft.connect_calls == 2u);

    /* Second reconnect attempt succeeds and sends only CONNECT. */
    tc.ft.now_ms = 300u;
    tc.ft.connect_status = BH_MQTT_IO_OK;
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(tc.ft.connect_calls == 3u);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_CONNECTING);
    uint8_t expected[64];
    const size_t expected_len = expected_connect_bytes(expected, sizeof(expected), 0u);
    assert(tc.ft.out_len == expected_len);
    assert(memcmp(tc.ft.out, expected, expected_len) == 0);

    const uint8_t connack[4] = {0x20u, 0x02u, 0x00u, 0x00u};
    fake_push_rx(&tc.ft, connack, sizeof(connack));
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_CONNECTED);
    assert(tc.client.reconnect_attempts == 0u);
    assert(bh_mqtt_client_delivery_state(&tc.client, id, &dstate) == BH_MQTT_OK);
    assert(dstate == BH_MQTT_DELIVERY_UNCERTAIN); /* no automatic replay */
    assert(bh_mqtt_client_delivery_release(&tc.client, id) == BH_MQTT_OK);

    uint16_t next_id = 0u;
    assert(bh_mqtt_client_publish_qos1(&tc.client, &pub, &next_id) == BH_MQTT_OK);
    assert(next_id == 2u);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    fake_push_puback(&tc.ft, next_id);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_delivery_state(&tc.client, next_id, &dstate) == BH_MQTT_OK);
    assert(dstate == BH_MQTT_DELIVERY_ACKNOWLEDGED);
    assert(bh_mqtt_client_delivery_release(&tc.client, next_id) == BH_MQTT_OK);

    /* Attempt counter exhaustion faults the client. */
    setup_client(&tc, 0u, 0u, 1u, 50u, 50u, 2u, 512u, 0u, 0u);
    start_and_connect(&tc);
    tc.ft.read_status = BH_MQTT_IO_CLOSED;
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_DISCONNECTED);
    tc.ft.read_status = BH_MQTT_IO_WOULD_BLOCK;
    tc.ft.now_ms = 50u;
    tc.ft.connect_status = BH_MQTT_IO_ERROR;
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_ERR_TRANSPORT);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_FAULTED);
    assert(bh_mqtt_client_get_last_error(&tc.client) == BH_MQTT_ERR_TRANSPORT);
    assert(tc.ft.connect_calls == 2u);
}

static void test_malformed_packets_and_reset(void) {
    test_client_t tc;
    setup_client(&tc, 0u, 0u, 0u, 0u, 0u, 2u, 128u, 0u, 0u);
    assert(bh_mqtt_client_start(&tc.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    const uint8_t bad_connack_len[5] = {0x20u, 0x03u, 0x00u, 0x00u, 0x00u};
    fake_push_rx(&tc.ft, bad_connack_len, sizeof(bad_connack_len));
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_ERR_BAD_FRAME);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_FAULTED);
    assert(bh_mqtt_client_get_last_error(&tc.client) == BH_MQTT_ERR_BAD_FRAME);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_FAULTED);

    /* Reset clears the stream fault and allows a new connection. */
    assert(bh_mqtt_client_reset(&tc.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_DISCONNECTED);
    assert(bh_mqtt_client_get_last_error(&tc.client) == BH_MQTT_OK);
    uint8_t expected[64];
    const size_t expected_len = expected_connect_bytes(expected, sizeof(expected), 0u);
    tc.ft.out_len = 0u;
    assert(bh_mqtt_client_start(&tc.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    assert(tc.ft.out_len == expected_len);
    assert(memcmp(tc.ft.out, expected, expected_len) == 0);

    /* Declared packet larger than max_packet_size. */
    setup_client(&tc, 0u, 0u, 0u, 0u, 0u, 2u, 128u, 0u, 0u);
    assert(bh_mqtt_client_start(&tc.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_OK);
    const uint8_t huge[5] = {0x20u, 0xFFu, 0xFFu, 0xFFu, 0x7Fu};
    fake_push_rx(&tc.ft, huge, sizeof(huge));
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_ERR_PACKET_TOO_LARGE);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_FAULTED);
    assert(bh_mqtt_client_get_last_error(&tc.client) == BH_MQTT_ERR_PACKET_TOO_LARGE);

    /* Server QoS 1 PUBLISH is rejected (no subscriptions in this client). */
    setup_default(&tc);
    start_and_connect(&tc);
    const uint8_t publish_qos1[] = {0x32u, 0x06u, 0x00u, 0x01u, 'a', 0x00u, 0x01u, 'x'};
    fake_push_rx(&tc.ft, publish_qos1, sizeof(publish_qos1));
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_ERR_UNSUPPORTED_QOS);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_FAULTED);

    /* Server QoS 0 PUBLISH is rejected as an unsupported packet. */
    setup_default(&tc);
    start_and_connect(&tc);
    const uint8_t publish_qos0[] = {0x30u, 0x03u, 0x00u, 0x01u, 'a'};
    fake_push_rx(&tc.ft, publish_qos0, sizeof(publish_qos0));
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_ERR_UNSUPPORTED_PACKET);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_FAULTED);

    /* Bad CONNACK fixed flags. */
    setup_default(&tc);
    start_and_connect(&tc);
    const uint8_t bad_connack_flags[4] = {0x21u, 0x02u, 0x00u, 0x00u};
    fake_push_rx(&tc.ft, bad_connack_flags, sizeof(bad_connack_flags));
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_ERR_BAD_FRAME);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_FAULTED);

    /* Second CONNACK after the session is established. */
    setup_default(&tc);
    start_and_connect(&tc);
    const uint8_t connack[4] = {0x20u, 0x02u, 0x00u, 0x00u};
    fake_push_rx(&tc.ft, connack, sizeof(connack));
    assert(bh_mqtt_client_step(&tc.client) == BH_MQTT_ERR_UNEXPECTED_PACKET);
    assert(bh_mqtt_client_get_state(&tc.client) == BH_MQTT_CLIENT_FAULTED);
    assert(bh_mqtt_client_get_last_error(&tc.client) == BH_MQTT_ERR_UNEXPECTED_PACKET);
}

static void test_independent_clients(void) {
    test_client_t a;
    test_client_t b;
    setup_default(&a);
    setup_default(&b);
    const uint8_t connack[4] = {0x20u, 0x02u, 0x00u, 0x00u};
    assert(bh_mqtt_client_start(&a.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_start(&b.client) == BH_MQTT_OK);
    fake_push_rx(&a.ft, connack, sizeof(connack));
    fake_push_rx(&b.ft, connack, sizeof(connack));
    assert(bh_mqtt_client_step(&a.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_step(&b.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_get_state(&a.client) == BH_MQTT_CLIENT_CONNECTED);
    assert(bh_mqtt_client_get_state(&b.client) == BH_MQTT_CLIENT_CONNECTED);
    a.ft.out_len = 0u;
    b.ft.out_len = 0u;

    const bh_mqtt_publish_t pub = {
        .topic = "t",
        .topic_len = 1u,
        .payload = (const uint8_t *)"x",
        .payload_len = 1u,
        .retain = false,
    };
    uint16_t ida = 0u, idb = 0u, idb2 = 0u;
    assert(bh_mqtt_client_publish_qos1(&a.client, &pub, &ida) == BH_MQTT_OK);
    assert(bh_mqtt_client_publish_qos1(&b.client, &pub, &idb) == BH_MQTT_OK);
    assert(ida == 1u && idb == 1u);
    assert(bh_mqtt_client_step(&a.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_step(&b.client) == BH_MQTT_OK);

    /* Acknowledge only client B. */
    fake_push_puback(&b.ft, idb);
    assert(bh_mqtt_client_step(&b.client) == BH_MQTT_OK);
    bh_mqtt_delivery_state_t dstate = BH_MQTT_DELIVERY_PENDING;
    assert(bh_mqtt_client_delivery_state(&b.client, idb, &dstate) == BH_MQTT_OK);
    assert(dstate == BH_MQTT_DELIVERY_ACKNOWLEDGED);
    assert(bh_mqtt_client_delivery_state(&a.client, ida, &dstate) == BH_MQTT_OK);
    assert(dstate == BH_MQTT_DELIVERY_PENDING);
    assert(bh_mqtt_client_delivery_release(&b.client, idb) == BH_MQTT_OK);

    /* Fault client A; client B keeps working with its own id space. */
    a.ft.read_status = BH_MQTT_IO_CLOSED;
    assert(bh_mqtt_client_step(&a.client) == BH_MQTT_ERR_TRANSPORT);
    assert(bh_mqtt_client_get_state(&a.client) == BH_MQTT_CLIENT_FAULTED);
    assert(bh_mqtt_client_get_state(&b.client) == BH_MQTT_CLIENT_CONNECTED);
    assert(bh_mqtt_client_delivery_state(&a.client, ida, &dstate) == BH_MQTT_OK);
    assert(dstate == BH_MQTT_DELIVERY_UNCERTAIN);

    assert(bh_mqtt_client_publish_qos1(&b.client, &pub, &idb2) == BH_MQTT_OK);
    assert(idb2 == 2u);
    assert(bh_mqtt_client_step(&b.client) == BH_MQTT_OK);
    fake_push_puback(&b.ft, idb2);
    assert(bh_mqtt_client_step(&b.client) == BH_MQTT_OK);
    assert(bh_mqtt_client_delivery_state(&b.client, idb2, &dstate) == BH_MQTT_OK);
    assert(dstate == BH_MQTT_DELIVERY_ACKNOWLEDGED);
    assert(bh_mqtt_client_get_state(&b.client) == BH_MQTT_CLIENT_CONNECTED);
}

int main(void) {
    test_init_validation();
    test_connect_success_and_graceful_disconnect();
    test_connect_rejected_and_session_rules();
    test_connect_timeouts();
    test_qos0_publish_and_partial_writes();
    test_qos1_acknowledgement_and_fragmented_puback();
    test_invalid_duplicate_unexpected_puback();
    test_pending_and_tx_capacity();
    test_packet_id_rollover_and_collision();
    test_keepalive_and_pingresp_timeout();
    test_connection_failure_during_transmission();
    test_reconnect_policy_and_recovery();
    test_malformed_packets_and_reset();
    test_independent_clients();
    printf("PASS: test_mqtt_client (lifecycle, CONNACK, QoS0/QoS1, PUBACK, rollover, keepalive, reconnect, partial writes, malformed, isolation)\n");
    return 0;
}
