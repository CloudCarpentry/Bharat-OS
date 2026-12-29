/*
 * Host-only MQTT 3.1.1 telemetry demonstration for BH-IND-003A.
 *
 * POSIX sockets live here in the example, never in the portable MQTT library.
 * The telemetry values are synthetic (simulated meter), not hardware readings.
 * The demo connects only to 127.0.0.1 so it cannot reach an external network.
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

#include "bharat/stacks/mqtt/mqtt.h"

#define DEMO_TIMEOUT_MS 5000u
#define DEMO_STREAM_CAP 512u
#define DEMO_TOPIC "bharat/energy/meter01/telemetry"

static uint64_t now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0u;
    }
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static int remaining_ms(uint64_t deadline_ms) {
    const uint64_t now = now_ms();
    if (now >= deadline_ms) {
        return 0;
    }
    const uint64_t diff = deadline_ms - now;
    return (diff > 1000000u) ? 1000000 : (int)diff;
}

static bool send_all(int fd, const uint8_t *buf, size_t len, uint64_t deadline_ms) {
    size_t sent = 0u;
    while (sent < len) {
        struct pollfd pfd = {.fd = fd, .events = POLLOUT};
        const int timeout = remaining_ms(deadline_ms);
        if (timeout <= 0) {
            return false;
        }
        const int pr = poll(&pfd, 1, timeout);
        if (pr < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (pr == 0) {
            return false;
        }
        const ssize_t n = send(fd, buf + sent, len - sent, 0);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
                continue;
            }
            return false;
        }
        sent += (size_t)n;
    }
    return true;
}

static bool read_next_packet(int fd,
                             bh_mqtt_stream_t *stream,
                             bh_mqtt_stream_packet_t *out,
                             uint64_t deadline_ms) {
    for (;;) {
        const bh_mqtt_status_t st = bh_mqtt_stream_next(stream, out);
        if (st == BH_MQTT_OK) {
            return true;
        }
        if (st != BH_MQTT_NEED_MORE) {
            fprintf(stderr, "stream error: %d\n", (int)st);
            return false;
        }
        const int timeout = remaining_ms(deadline_ms);
        if (timeout <= 0) {
            fprintf(stderr, "timeout waiting for MQTT packet\n");
            return false;
        }
        struct pollfd pfd = {.fd = fd, .events = POLLIN};
        const int pr = poll(&pfd, 1, timeout);
        if (pr < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (pr == 0) {
            fprintf(stderr, "timeout waiting for MQTT packet\n");
            return false;
        }
        uint8_t tmp[256];
        const ssize_t n = recv(fd, tmp, sizeof(tmp), 0);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
                continue;
            }
            return false;
        }
        if (n == 0) {
            fprintf(stderr, "peer closed connection\n");
            return false;
        }
        size_t consumed = 0u;
        const bh_mqtt_status_t feed = bh_mqtt_stream_feed(stream, tmp, (size_t)n, &consumed);
        if (feed != BH_MQTT_OK || consumed != (size_t)n) {
            fprintf(stderr, "stream feed error: %d\n", (int)feed);
            return false;
        }
    }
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
            const int timeout = remaining_ms(deadline);
            if (timeout <= 0) {
                close(fd);
                return -1;
            }
            const int pr = poll(&pfd, 1, timeout);
            if (pr < 0) {
                if (errno == EINTR) {
                    continue;
                }
                close(fd);
                return -1;
            }
            if (pr == 0) {
                close(fd);
                return -1;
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

    const int fd = connect_loopback((uint16_t)port_arg);
    if (fd < 0) {
        fprintf(stderr, "cannot connect to 127.0.0.1:%ld\n", port_arg);
        return 1;
    }

    uint8_t stream_buf[DEMO_STREAM_CAP];
    bh_mqtt_stream_t stream;
    if (bh_mqtt_stream_init(&stream, stream_buf, sizeof(stream_buf), sizeof(stream_buf)) !=
        BH_MQTT_OK) {
        close(fd);
        return 1;
    }

    const char *client_id = "bhmeterm01";
    const bh_mqtt_connect_t conn = {
        .client_id = client_id,
        .client_id_len = strlen(client_id),
        .keep_alive_s = 30u,
        .clean_session = true,
    };
    uint8_t packet[DEMO_STREAM_CAP];
    size_t packet_len = 0u;
    if (bh_mqtt_encode_connect(&conn, packet, sizeof(packet), &packet_len) != BH_MQTT_OK ||
        !send_all(fd, packet, packet_len, now_ms() + DEMO_TIMEOUT_MS)) {
        fprintf(stderr, "CONNECT send failed\n");
        close(fd);
        return 1;
    }

    bh_mqtt_stream_packet_t view;
    bh_mqtt_connack_t connack;
    if (!read_next_packet(fd, &stream, &view, now_ms() + DEMO_TIMEOUT_MS) ||
        view.type != BH_MQTT_PACKET_CONNACK ||
        bh_mqtt_decode_connack(view.data, view.len, &connack) != BH_MQTT_OK ||
        connack.return_code != BH_MQTT_CONNACK_ACCEPTED) {
        fprintf(stderr, "CONNACK not accepted\n");
        close(fd);
        return 1;
    }
    printf("DEMO: CONNECTED (simulated telemetry, host fixture)\n");

    for (long sample = 1; sample <= count_arg; sample++) {
        char payload[256];
        const size_t payload_len = make_telemetry_payload((uint32_t)sample, payload, sizeof(payload));
        if (payload_len == 0u) {
            fprintf(stderr, "payload formatting failed\n");
            close(fd);
            return 1;
        }
        const bh_mqtt_publish_t pub = {
            .topic = DEMO_TOPIC,
            .topic_len = strlen(DEMO_TOPIC),
            .payload = (const uint8_t *)payload,
            .payload_len = payload_len,
            .retain = false,
        };
        if (bh_mqtt_encode_publish_qos0(&pub, packet, sizeof(packet), &packet_len) != BH_MQTT_OK ||
            !send_all(fd, packet, packet_len, now_ms() + DEMO_TIMEOUT_MS)) {
            fprintf(stderr, "PUBLISH send failed\n");
            close(fd);
            return 1;
        }
        printf("DEMO: PUBLISHED topic=%s sample=%ld bytes=%zu\n",
               DEMO_TOPIC, sample, payload_len);
    }

    if (bh_mqtt_encode_pingreq(packet, sizeof(packet), &packet_len) != BH_MQTT_OK ||
        !send_all(fd, packet, packet_len, now_ms() + DEMO_TIMEOUT_MS) ||
        !read_next_packet(fd, &stream, &view, now_ms() + DEMO_TIMEOUT_MS) ||
        view.type != BH_MQTT_PACKET_PINGRESP ||
        bh_mqtt_decode_pingresp(view.data, view.len) != BH_MQTT_OK) {
        fprintf(stderr, "PINGREQ/PINGRESP failed\n");
        close(fd);
        return 1;
    }
    printf("DEMO: PINGRESP\n");

    if (bh_mqtt_encode_disconnect(packet, sizeof(packet), &packet_len) != BH_MQTT_OK ||
        !send_all(fd, packet, packet_len, now_ms() + DEMO_TIMEOUT_MS)) {
        fprintf(stderr, "DISCONNECT send failed\n");
        close(fd);
        return 1;
    }
    printf("DEMO: DISCONNECT\n");
    close(fd);
    return 0;
}
