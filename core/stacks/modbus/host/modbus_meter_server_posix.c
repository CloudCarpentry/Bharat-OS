#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "modbus_meter_server_posix.h"

#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

static void server_sleep_ns(uint64_t delay_ns) {
    if (delay_ns == 0u) {
        return;
    }
    struct timespec req;
    req.tv_sec = (time_t)(delay_ns / 1000000000ULL);
    req.tv_nsec = (long)(delay_ns % 1000000000ULL);
    struct timespec rem;
    while (nanosleep(&req, &rem) != 0 && errno == EINTR) {
        req = rem;
    }
}

static int server_wait_client(int fd, const atomic_bool *stop, int timeout_ms) {
    for (;;) {
        if (stop && atomic_load(stop)) {
            return 0;
        }
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        const int rc = poll(&pfd, 1, timeout_ms);
        if (rc > 0) {
            return 1;
        }
        if (rc == 0) {
            return 0;
        }
        if (errno != EINTR) {
            return -1;
        }
    }
}

static int server_send_all(bh_modbus_meter_server_t *server,
                           int fd,
                           const uint8_t *buf,
                           size_t len,
                           uint64_t deadline_ns) {
    size_t total = 0u;
    while (total < len) {
        const ssize_t n = send(fd, buf + total, len - total, MSG_NOSIGNAL);
        if (n > 0) {
            total += (size_t)n;
            server->stats.bytes_sent += (uint64_t)n;
            continue;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            const uint64_t now = bh_modbus_posix_now_ns();
            if (now >= deadline_ns) {
                return -1;
            }
            uint64_t remain = deadline_ns - now;
            uint64_t ms = (remain + 999999ULL) / 1000000ULL;
            if (ms > (uint64_t)INT_MAX) {
                ms = (uint64_t)INT_MAX;
            }
            struct pollfd pfd;
            pfd.fd = fd;
            pfd.events = POLLOUT;
            pfd.revents = 0;
            const int prc = poll(&pfd, 1, (int)ms);
            if (prc > 0) {
                continue;
            }
            if (prc == 0) {
                return -1;
            }
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        return -1;
    }
    return 0;
}

static int server_send_response(bh_modbus_meter_server_t *server,
                                int fd,
                                const uint8_t *buf,
                                size_t len) {
    const uint64_t deadline_ns = bh_modbus_posix_now_ns() + 1000000000ULL;
    const size_t chunk = server->config.response_chunk_size;
    if (chunk == 0u || chunk >= len) {
        if (server_send_all(server, fd, buf, len, deadline_ns) != 0) {
            return -1;
        }
    } else {
        size_t off = 0u;
        while (off < len) {
            size_t n = len - off;
            if (n > chunk) {
                n = chunk;
            }
            if (server_send_all(server, fd, buf + off, n, deadline_ns) != 0) {
                return -1;
            }
            off += n;
            if (off < len && server->config.response_chunk_delay_ns > 0u) {
                server_sleep_ns(server->config.response_chunk_delay_ns);
            }
        }
    }
    server->stats.responses_sent++;
    return 0;
}

/* Returns 1 to keep the connection, 0 to close it, 2 when the server should stop. */
static int server_handle_request(bh_modbus_meter_server_t *server,
                                 int fd,
                                 const bh_modbus_tcp_header_t *hdr,
                                 const bh_modbus_pdu_t *req) {
    server->stats.requests++;

    bh_modbus_pdu_t resp = {0};
    (void)bh_modbus_server_handle_pdu(&server->sim->map, req, &resp);
    if ((resp.fc & BH_MODBUS_FC_EXCEPTION_BIT) != 0u) {
        server->stats.exceptions_sent++;
    }

    uint8_t frame[BH_MODBUS_TCP_MAX_ADU];
    size_t frame_len = 0u;
    if (bh_modbus_tcp_encode(hdr->transaction_id, hdr->unit_id, &resp,
                             frame, sizeof(frame), &frame_len) != BH_MODBUS_OK) {
        return 0;
    }

    const bool apply_fault = !server->fault_applied &&
                             server->config.fault != BH_MODBUS_METER_FAULT_NONE;
    if (apply_fault) {
        server->fault_applied = true;
        server->stats.fault_events++;
        switch (server->config.fault) {
            case BH_MODBUS_METER_FAULT_DISCONNECT:
                return 0;
            case BH_MODBUS_METER_FAULT_TRUNCATE: {
                size_t cut = server->config.truncate_bytes;
                if (cut == 0u) {
                    cut = frame_len / 2u;
                }
                if (cut >= frame_len) {
                    cut = (frame_len > 0u) ? frame_len - 1u : 0u;
                }
                if (cut > 0u) {
                    const uint64_t dl = bh_modbus_posix_now_ns() + 1000000000ULL;
                    (void)server_send_all(server, fd, frame, cut, dl);
                    server->stats.bytes_sent += 0u;
                }
                return 0;
            }
            case BH_MODBUS_METER_FAULT_PARTIAL_TIMEOUT: {
                size_t cut = server->config.truncate_bytes;
                if (cut == 0u) {
                    cut = 5u;
                }
                if (cut >= frame_len) {
                    cut = (frame_len > 0u) ? frame_len - 1u : 0u;
                }
                if (cut > 0u) {
                    const uint64_t dl = bh_modbus_posix_now_ns() + 1000000000ULL;
                    (void)server_send_all(server, fd, frame, cut, dl);
                }
                server_sleep_ns(server->config.fault_delay_ns);
                return 0;
            }
            case BH_MODBUS_METER_FAULT_BAD_TX_ID: {
                const uint16_t bad_tx = (uint16_t)(hdr->transaction_id + 1u);
                if (bh_modbus_tcp_encode(bad_tx, hdr->unit_id, &resp,
                                         frame, sizeof(frame), &frame_len) != BH_MODBUS_OK) {
                    return 0;
                }
                break;
            }
            case BH_MODBUS_METER_FAULT_BAD_PROTO_ID:
                if (frame_len >= 4u) {
                    frame[3] = 0x01u;
                }
                break;
            case BH_MODBUS_METER_FAULT_DELAY:
                server_sleep_ns(server->config.fault_delay_ns);
                break;
            case BH_MODBUS_METER_FAULT_EXTRA_RESPONSE: {
                uint8_t combined[BH_MODBUS_TCP_STREAM_BUF_CAP];
                memcpy(combined, frame, frame_len);
                size_t extra_len = 0u;
                if (bh_modbus_tcp_encode((uint16_t)(hdr->transaction_id + 1u),
                                         hdr->unit_id, &resp,
                                         combined + frame_len,
                                         sizeof(combined) - frame_len,
                                         &extra_len) == BH_MODBUS_OK &&
                    extra_len > 0u) {
                    const size_t combined_len = frame_len + extra_len;
                    const uint64_t dl = bh_modbus_posix_now_ns() + 1000000000ULL;
                    if (server_send_all(server, fd, combined, combined_len, dl) == 0) {
                        server->stats.responses_sent++;
                    }
                }
                return 0;
            }
            case BH_MODBUS_METER_FAULT_NONE:
            default:
                break;
        }
    }

    if (server_send_response(server, fd, frame, frame_len) != 0) {
        return 0;
    }
    if (server->config.close_after_each_response) {
        return 0;
    }
    if (server->config.max_requests > 0u &&
        server->stats.requests >= server->config.max_requests) {
        return 2;
    }
    return 1;
}

static void server_handle_client(bh_modbus_meter_server_t *server,
                                 int fd,
                                 const atomic_bool *stop) {
    server->stats.accepted_connections++;
    bh_modbus_tcp_stream_t stream;
    (void)bh_modbus_tcp_stream_init(&stream);
    uint8_t rx[BH_MODBUS_TCP_MAX_ADU];

    for (;;) {
        if (stop && atomic_load(stop)) {
            return;
        }
        if (server->config.max_requests > 0u &&
            server->stats.requests >= server->config.max_requests) {
            return;
        }
        const int ready = server_wait_client(fd, stop, 50);
        if (ready < 0) {
            return;
        }
        if (ready == 0) {
            continue;
        }
        const ssize_t n = recv(fd, rx, sizeof(rx), 0);
        if (n == 0) {
            return;
        }
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
                continue;
            }
            return;
        }
        if (bh_modbus_tcp_stream_feed(&stream, rx, (size_t)n) != BH_MODBUS_OK) {
            return;
        }
        for (;;) {
            bh_modbus_tcp_header_t hdr = {0};
            bh_modbus_pdu_t req = {0};
            const bh_modbus_status_t st = bh_modbus_tcp_stream_next(&stream, &hdr, &req);
            if (st == BH_MODBUS_NEED_MORE) {
                break;
            }
            if (st != BH_MODBUS_OK) {
                return;
            }
            const int keep = server_handle_request(server, fd, &hdr, &req);
            if (keep == 0) {
                return;
            }
            if (keep == 2) {
                return;
            }
        }
    }
}

bh_modbus_status_t bh_modbus_meter_server_init(bh_modbus_meter_server_t *server,
                                               const bh_modbus_meter_server_config_t *config,
                                               bh_modbus_meter_sim_t *sim,
                                               uint16_t *out_port) {
    if (!server || !config || !sim) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    memset(server, 0, sizeof(*server));
    server->listener.fd = -1;
    server->sim = sim;
    server->config = *config;
    server->fault_applied = false;
    const bh_modbus_status_t st = bh_modbus_posix_listener_init(&server->listener,
                                                                 config->port,
                                                                 out_port);
    return st;
}

void bh_modbus_meter_server_run(bh_modbus_meter_server_t *server,
                                const atomic_bool *stop) {
    if (!server || server->listener.fd < 0) {
        return;
    }
    for (;;) {
        if (stop && atomic_load(stop)) {
            return;
        }
        if (server->config.max_requests > 0u &&
            server->stats.requests >= server->config.max_requests) {
            return;
        }
        const uint64_t deadline = bh_modbus_posix_now_ns() + 50000000ULL;
        int client_fd = -1;
        if (bh_modbus_posix_listener_accept(&server->listener, &client_fd, deadline) != 0) {
            continue;
        }
        server_handle_client(server, client_fd, stop);
        (void)close(client_fd);
    }
}

const bh_modbus_meter_server_stats_t *bh_modbus_meter_server_stats(
    const bh_modbus_meter_server_t *server) {
    return server ? &server->stats : NULL;
}

void bh_modbus_meter_server_close(bh_modbus_meter_server_t *server) {
    if (!server) {
        return;
    }
    bh_modbus_posix_listener_close(&server->listener);
}
