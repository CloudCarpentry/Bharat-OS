/*
 * Host-only MQTT 3.1.1 bidirectional telemetry demonstration for
 * BH-IND-003B/003C.
 *
 * POSIX sockets live here in the example, never in the portable MQTT library.
 * The telemetry values are synthetic (simulated meter), not hardware readings.
 * The demo connects only to 127.0.0.1 so it cannot reach an external network.
 * Each sample is published at QoS 1 and reported only after its PUBACK arrives.
 * The client also subscribes to a configuration topic, validates a simulated
 * reporting-interval message, acknowledges it at QoS 1 and unsubscribes before
 * disconnecting. The received configuration only changes a simulated value in
 * this demo; it is never connected to hardware control or privileged actions.
 */
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "bharat/stacks/mqtt/mqtt_client.h"

#define DEMO_TIMEOUT_MS 5000u
#define DEMO_BUF_CAP 512u
#define DEMO_TOPIC "bharat/energy/meter01/telemetry"
#define DEMO_CONFIG_TOPIC "bharat/energy/meter01/config"

typedef struct {
    int fd;
    bool open;
} demo_transport_t;

typedef struct {
    bool config_received;
    bool config_reported;
    uint32_t reporting_interval_s;
} demo_app_t;

static uint64_t now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0u;
    }
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static bh_mqtt_io_status_t demo_connect(void *ctx) {
    demo_transport_t *t = (demo_transport_t *)ctx;
    t->open = true;
    return BH_MQTT_IO_OK;
}

static void demo_close(void *ctx) {
    demo_transport_t *t = (demo_transport_t *)ctx;
    if (t->fd >= 0) {
        close(t->fd);
        t->fd = -1;
    }
    t->open = false;
}

static bh_mqtt_io_status_t demo_write(void *ctx,
                                      const uint8_t *data,
                                      size_t len,
                                      size_t *written) {
    demo_transport_t *t = (demo_transport_t *)ctx;
    *written = 0u;
    if (t->fd < 0) {
        return BH_MQTT_IO_CLOSED;
    }
    const ssize_t n = send(t->fd, data, len, 0);
    if (n > 0) {
        *written = (size_t)n;
        return BH_MQTT_IO_OK;
    }
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
        return BH_MQTT_IO_WOULD_BLOCK;
    }
    if (n == 0) {
        return BH_MQTT_IO_CLOSED;
    }
    return BH_MQTT_IO_ERROR;
}

static bh_mqtt_io_status_t demo_read(void *ctx,
                                     uint8_t *data,
                                     size_t cap,
                                     size_t *read_len) {
    demo_transport_t *t = (demo_transport_t *)ctx;
    *read_len = 0u;
    if (t->fd < 0) {
        return BH_MQTT_IO_CLOSED;
    }
    const ssize_t n = recv(t->fd, data, cap, 0);
    if (n > 0) {
        *read_len = (size_t)n;
        return BH_MQTT_IO_OK;
    }
    if (n == 0) {
        return BH_MQTT_IO_CLOSED;
    }
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
        return BH_MQTT_IO_WOULD_BLOCK;
    }
    return BH_MQTT_IO_ERROR;
}

static uint64_t demo_now_ms(void *ctx) {
    (void)ctx;
    return now_ms();
}

static int connect_loopback(uint16_t port) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        close(fd);
        return -1;
    }
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const uint64_t deadline = now_ms() + DEMO_TIMEOUT_MS;
    if (connect(fd, (const struct sockaddr *)&addr, sizeof(addr)) != 0) {
        if (errno != EINPROGRESS) {
            close(fd);
            return -1;
        }
        for (;;) {
            struct pollfd pfd = {.fd = fd, .events = POLLOUT};
            if (now_ms() >= deadline) {
                close(fd);
                return -1;
            }
            const int pr = poll(&pfd, 1, 10);
            if (pr < 0) {
                if (errno == EINTR) {
                    continue;
                }
                close(fd);
                return -1;
            }
            if (pr == 0) {
                continue;
            }
            break;
        }
        int so_error = 0;
        socklen_t so_len = sizeof(so_error);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_error, &so_len) != 0 || so_error != 0) {
            close(fd);
            return -1;
        }
    }
    return fd;
}

static bool payload_has_literal(const uint8_t *payload,
                                size_t len,
                                const char *literal) {
    const size_t n = strlen(literal);
    if (!payload || len < n) {
        return false;
    }
    for (size_t i = 0u; i + n <= len; i++) {
        if (memcmp(payload + i, literal, n) == 0) {
            return true;
        }
    }
    return false;
}

static bool parse_reporting_interval(const uint8_t *payload,
                                     size_t len,
                                     uint32_t *out_interval) {
    static const char key[] = "\"reporting_interval_s\":";
    const size_t key_len = sizeof(key) - 1u;
    if (!payload || len < key_len) {
        return false;
    }
    size_t pos = len;
    for (size_t i = 0u; i + key_len <= len; i++) {
        if (memcmp(payload + i, key, key_len) == 0) {
            pos = i + key_len;
            break;
        }
    }
    if (pos == len) {
        return false;
    }
    while (pos < len && (payload[pos] == ' ' || payload[pos] == '\t')) {
        pos++;
    }
    if (pos >= len || payload[pos] < '0' || payload[pos] > '9') {
        return false;
    }
    uint32_t value = 0u;
    while (pos < len && payload[pos] >= '0' && payload[pos] <= '9') {
        value = value * 10u + (uint32_t)(payload[pos] - '0');
        if (value > 60u) {
            return false;
        }
        pos++;
    }
    if (value < 1u) {
        return false;
    }
    *out_interval = value;
    return true;
}

static bh_mqtt_rx_result_t demo_on_message(void *ctx, const bh_mqtt_rx_message_t *msg) {
    demo_app_t *app = (demo_app_t *)ctx;
    const size_t topic_len = strlen(DEMO_CONFIG_TOPIC);
    if (msg->topic_len != topic_len ||
        memcmp(msg->topic, DEMO_CONFIG_TOPIC, topic_len) != 0) {
        return BH_MQTT_RX_REJECTED;
    }
    if (msg->qos != 1u ||
        !payload_has_literal(msg->payload, msg->payload_len, "\"simulated\":true") ||
        !payload_has_literal(msg->payload, msg->payload_len,
                             "\"source\":\"synthetic_broker\"")) {
        return BH_MQTT_RX_REJECTED;
    }
    uint32_t interval = 0u;
    if (!parse_reporting_interval(msg->payload, msg->payload_len, &interval)) {
        return BH_MQTT_RX_REJECTED;
    }
    app->reporting_interval_s = interval;
    app->config_received = true;
    return BH_MQTT_RX_ACCEPTED;
}

static void report_config_if_ready(demo_app_t *app) {
    if (app->config_received && !app->config_reported) {
        printf("DEMO: CONFIG_UPDATED reporting_interval_s=%u source=synthetic_broker\n",
               (unsigned)app->reporting_interval_s);
        app->config_reported = true;
    }
}

static size_t make_telemetry_payload(uint32_t sample, char *out, size_t out_cap) {
    /* Synthetic meter values, intentionally labelled as simulated. */
    const uint32_t voltage_dv = 2310u + (sample - 1u) * 5u; /* 0.1 V/LSB */
    const uint32_t current_ma = 5000u + (sample - 1u) * 10u; /* 1 mA/LSB */
    const uint32_t pf_centi = 98u;                           /* 0.01/LSB */
    const uint32_t apparent_va = (uint32_t)(((uint64_t)voltage_dv * current_ma) / 10000u);
    const uint32_t active_w = (uint32_t)(((uint64_t)apparent_va * pf_centi) / 100u);
    const uint32_t freq_chz = 4998u; /* 49.98 Hz */
    const int32_t temp_dc = 285 + (int32_t)(sample - 1u) * 5; /* 28.5 degC */
    const int32_t abs_temp = (temp_dc < 0) ? -temp_dc : temp_dc;
    const int n = snprintf(out, out_cap,
                           "{\"simulated\":true,\"source\":\"synthetic_meter\",\"sample\":%u,"
                           "\"voltage_v\":%u.%u,\"current_a\":%u.%03u,"
                           "\"active_power_w\":%u,\"apparent_power_va\":%u,"
                           "\"power_factor\":%u.%02u,\"frequency_hz\":%u.%02u,"
                           "\"temperature_c\":%s%d.%d}",
                           (unsigned)sample,
                           (unsigned)(voltage_dv / 10u), (unsigned)(voltage_dv % 10u),
                           (unsigned)(current_ma / 1000u), (unsigned)(current_ma % 1000u),
                           (unsigned)active_w, (unsigned)apparent_va,
                           (unsigned)(pf_centi / 100u), (unsigned)(pf_centi % 100u),
                           (unsigned)(freq_chz / 100u), (unsigned)(freq_chz % 100u),
                           (temp_dc < 0) ? "-" : "", (int)(abs_temp / 10), (int)(abs_temp % 10));
    if (n < 0 || (size_t)n >= out_cap) {
        return 0u;
    }
    return (size_t)n;
}

static void wait_io(const demo_transport_t *t, uint64_t deadline) {
    if (t->fd < 0 || now_ms() >= deadline) {
        return;
    }
    struct pollfd pfd = {.fd = t->fd, .events = POLLIN | POLLOUT};
    (void)poll(&pfd, 1, 10);
}

static bool drive_connected(demo_transport_t *t,
                            bh_mqtt_client_t *client,
                            uint64_t deadline) {
    for (;;) {
        const bh_mqtt_status_t st = bh_mqtt_client_step(client);
        if (st != BH_MQTT_OK) {
            fprintf(stderr, "client step error: %d\n", (int)st);
            return false;
        }
        if (bh_mqtt_client_get_state(client) == BH_MQTT_CLIENT_CONNECTED) {
            return true;
        }
        if (bh_mqtt_client_get_state(client) == BH_MQTT_CLIENT_FAULTED ||
            now_ms() >= deadline) {
            return false;
        }
        wait_io(t, deadline);
    }
}

static bool drive_acknowledged(demo_transport_t *t,
                               bh_mqtt_client_t *client,
                               uint16_t packet_id,
                               uint64_t deadline) {
    for (;;) {
        const bh_mqtt_status_t st = bh_mqtt_client_step(client);
        if (st != BH_MQTT_OK) {
            fprintf(stderr, "client step error: %d\n", (int)st);
            return false;
        }
        bh_mqtt_delivery_state_t dstate = BH_MQTT_DELIVERY_PENDING;
        if (bh_mqtt_client_delivery_state(client, packet_id, &dstate) == BH_MQTT_OK &&
            dstate == BH_MQTT_DELIVERY_ACKNOWLEDGED) {
            return true;
        }
        if (bh_mqtt_client_get_state(client) != BH_MQTT_CLIENT_CONNECTED ||
            now_ms() >= deadline) {
            return false;
        }
        wait_io(t, deadline);
    }
}

static bool drive_subscribed(demo_transport_t *t,
                             bh_mqtt_client_t *client,
                             const char *filter,
                             uint64_t deadline) {
    for (;;) {
        const bh_mqtt_status_t st = bh_mqtt_client_step(client);
        if (st != BH_MQTT_OK) {
            fprintf(stderr, "client step error: %d\n", (int)st);
            return false;
        }
        bh_mqtt_subscription_state_t sstate = BH_MQTT_SUBSCRIPTION_PENDING;
        if (bh_mqtt_client_subscription_state(client, filter, strlen(filter),
                                               &sstate, NULL) == BH_MQTT_OK &&
            sstate == BH_MQTT_SUBSCRIPTION_ACTIVE) {
            return true;
        }
        if (bh_mqtt_client_get_state(client) != BH_MQTT_CLIENT_CONNECTED ||
            now_ms() >= deadline) {
            return false;
        }
        wait_io(t, deadline);
    }
}

static bool drive_unsubscribed(demo_transport_t *t,
                               bh_mqtt_client_t *client,
                               const char *filter,
                               uint64_t deadline) {
    for (;;) {
        const bh_mqtt_status_t st = bh_mqtt_client_step(client);
        if (st != BH_MQTT_OK) {
            fprintf(stderr, "client step error: %d\n", (int)st);
            return false;
        }
        bh_mqtt_subscription_state_t sstate = BH_MQTT_SUBSCRIPTION_PENDING;
        if (bh_mqtt_client_subscription_state(client, filter, strlen(filter),
                                               &sstate, NULL) == BH_MQTT_ERR_NOT_FOUND) {
            return true;
        }
        if (bh_mqtt_client_get_state(client) != BH_MQTT_CLIENT_CONNECTED ||
            now_ms() >= deadline) {
            return false;
        }
        wait_io(t, deadline);
    }
}

static bool drive_disconnected(demo_transport_t *t,
                               bh_mqtt_client_t *client,
                               uint64_t deadline) {
    for (;;) {
        const bh_mqtt_status_t st = bh_mqtt_client_step(client);
        if (st != BH_MQTT_OK) {
            fprintf(stderr, "client step error: %d\n", (int)st);
            return false;
        }
        if (bh_mqtt_client_get_state(client) == BH_MQTT_CLIENT_DISCONNECTED) {
            return true;
        }
        if (bh_mqtt_client_get_state(client) == BH_MQTT_CLIENT_FAULTED ||
            now_ms() >= deadline) {
            return false;
        }
        wait_io(t, deadline);
    }
}

int main(int argc, char **argv) {
    long port_arg = 0;
    long count_arg = 3;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            port_arg = strtol(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--count") == 0 && i + 1 < argc) {
            count_arg = strtol(argv[++i], NULL, 10);
        } else {
            fprintf(stderr, "usage: %s --port <1..65535> [--count <1..100>]\n", argv[0]);
            return 2;
        }
    }
    if (port_arg < 1 || port_arg > 65535 || count_arg < 1 || count_arg > 100) {
        fprintf(stderr, "usage: %s --port <1..65535> [--count <1..100>]\n", argv[0]);
        return 2;
    }

    demo_transport_t dt = {.fd = connect_loopback((uint16_t)port_arg), .open = false};
    if (dt.fd < 0) {
        fprintf(stderr, "cannot connect to 127.0.0.1:%ld\n", port_arg);
        return 1;
    }

    const bh_mqtt_transport_t transport = {
        .ctx = &dt,
        .connect = demo_connect,
        .close = demo_close,
        .write = demo_write,
        .read = demo_read,
        .now_ms = demo_now_ms,
    };
    uint8_t rx_buf[DEMO_BUF_CAP];
    uint8_t tx_buf[DEMO_BUF_CAP];
    demo_app_t app = {0};
    const char *client_id = "bhmeterm01";
    const bh_mqtt_client_config_t cfg = {
        .transport = &transport,
        .client_id = client_id,
        .client_id_len = strlen(client_id),
        .keep_alive_s = 30u,
        .initial_packet_id = 0u,
        .max_packet_size = DEMO_BUF_CAP,
        .connect_timeout_ms = DEMO_TIMEOUT_MS,
        .pingresp_timeout_ms = DEMO_TIMEOUT_MS,
        .reconnect_initial_ms = 0u,
        .reconnect_max_ms = 0u,
        .max_reconnect_attempts = 0u,
        .max_pending = 4u,
        .rx_buffer = rx_buf,
        .rx_cap = sizeof(rx_buf),
        .tx_buffer = tx_buf,
        .tx_cap = sizeof(tx_buf),
        .app_ctx = &app,
        .on_message = demo_on_message,
        .max_subscriptions = 2u,
    };
    bh_mqtt_client_t client;
    if (bh_mqtt_client_init(&client, &cfg) != BH_MQTT_OK) {
        fprintf(stderr, "client init failed\n");
        return 1;
    }
    if (bh_mqtt_client_start(&client) != BH_MQTT_OK ||
        !drive_connected(&dt, &client, now_ms() + DEMO_TIMEOUT_MS)) {
        fprintf(stderr, "CONNECT failed\n");
        bh_mqtt_client_reset(&client);
        return 1;
    }
    printf("DEMO: CONNECTED (simulated telemetry, host fixture, QoS 1)\n");

    uint16_t sub_packet_id = 0u;
    if (bh_mqtt_client_subscribe(&client, DEMO_CONFIG_TOPIC, strlen(DEMO_CONFIG_TOPIC),
                                 1u, &sub_packet_id) != BH_MQTT_OK ||
        !drive_subscribed(&dt, &client, DEMO_CONFIG_TOPIC, now_ms() + DEMO_TIMEOUT_MS)) {
        fprintf(stderr, "SUBSCRIBE failed\n");
        bh_mqtt_client_reset(&client);
        return 1;
    }
    printf("DEMO: SUBSCRIBED filter=%s packet_id=%u granted_qos=1\n",
           DEMO_CONFIG_TOPIC, (unsigned)sub_packet_id);

    for (long sample = 1; sample <= count_arg; sample++) {
        char payload[256];
        const size_t payload_len =
            make_telemetry_payload((uint32_t)sample, payload, sizeof(payload));
        if (payload_len == 0u) {
            fprintf(stderr, "payload formatting failed\n");
            bh_mqtt_client_reset(&client);
            return 1;
        }
        const bh_mqtt_publish_t pub = {
            .topic = DEMO_TOPIC,
            .topic_len = strlen(DEMO_TOPIC),
            .payload = (const uint8_t *)payload,
            .payload_len = payload_len,
            .retain = false,
        };
        uint16_t packet_id = 0u;
        if (bh_mqtt_client_publish_qos1(&client, &pub, &packet_id) != BH_MQTT_OK) {
            fprintf(stderr, "PUBLISH queue failed\n");
            bh_mqtt_client_reset(&client);
            return 1;
        }
        printf("DEMO: QUEUED sample=%ld packet_id=%u bytes=%zu\n",
               sample, (unsigned)packet_id, payload_len);
        if (!drive_acknowledged(&dt, &client, packet_id, now_ms() + DEMO_TIMEOUT_MS)) {
            fprintf(stderr, "PUBACK not received for sample %ld\n", sample);
            bh_mqtt_client_reset(&client);
            return 1;
        }
        printf("DEMO: ACKNOWLEDGED sample=%ld packet_id=%u bytes=%zu\n",
               sample, (unsigned)packet_id, payload_len);
        (void)bh_mqtt_client_delivery_release(&client, packet_id);
        report_config_if_ready(&app);
    }
    report_config_if_ready(&app);
    if (!app.config_received) {
        fprintf(stderr, "simulated configuration was not received\n");
        bh_mqtt_client_reset(&client);
        return 1;
    }

    uint16_t unsub_packet_id = 0u;
    if (bh_mqtt_client_unsubscribe(&client, DEMO_CONFIG_TOPIC,
                                    strlen(DEMO_CONFIG_TOPIC),
                                    &unsub_packet_id) != BH_MQTT_OK ||
        !drive_unsubscribed(&dt, &client, DEMO_CONFIG_TOPIC, now_ms() + DEMO_TIMEOUT_MS)) {
        fprintf(stderr, "UNSUBSCRIBE failed\n");
        bh_mqtt_client_reset(&client);
        return 1;
    }
    printf("DEMO: UNSUBSCRIBED filter=%s packet_id=%u\n",
           DEMO_CONFIG_TOPIC, (unsigned)unsub_packet_id);

    if (bh_mqtt_client_disconnect(&client) != BH_MQTT_OK ||
        !drive_disconnected(&dt, &client, now_ms() + DEMO_TIMEOUT_MS)) {
        fprintf(stderr, "DISCONNECT failed\n");
        bh_mqtt_client_reset(&client);
        return 1;
    }
    printf("DEMO: DISCONNECT\n");
    (void)bh_mqtt_client_reset(&client);
    return 0;
}
