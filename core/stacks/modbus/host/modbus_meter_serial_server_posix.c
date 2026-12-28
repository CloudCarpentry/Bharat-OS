#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 600
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "modbus_meter_serial_server_posix.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static void serial_server_sleep_ns(uint64_t delay_ns) {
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

static int serial_server_set_nonblocking(int fd) {
    int flags;
    do {
        flags = fcntl(fd, F_GETFL, 0);
    } while (flags < 0 && errno == EINTR);
    if (flags < 0) {
        return -1;
    }
    int rc;
    do {
        rc = fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    } while (rc < 0 && errno == EINTR);
    return rc;
}

static int serial_server_write_all(bh_modbus_serial_meter_server_t *server,
                                   const uint8_t *buf,
                                   size_t len,
                                   uint64_t deadline_ns) {
    size_t total = 0u;
    while (total < len) {
        const ssize_t n = write(server->master_fd, buf + total, len - total);
        if (n > 0) {
            total += (size_t)n;
            server->stats.bytes_sent += (uint64_t)n;
            continue;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            const uint64_t now = bh_modbus_serial_posix_now_ns();
            if (now >= deadline_ns) {
                return -1;
            }
            uint64_t ms = ((deadline_ns - now) + 999999ULL) / 1000000ULL;
            if (ms > (uint64_t)INT_MAX) {
                ms = (uint64_t)INT_MAX;
            }
            struct pollfd pfd;
            pfd.fd = server->master_fd;
            pfd.events = POLLOUT;
            pfd.revents = 0;
            const int prc = poll(&pfd, 1, (int)ms);
            if (prc > 0 || (prc < 0 && errno == EINTR)) {
                continue;
            }
            return -1;
        }
        return -1;
    }
    return 0;
}

static void serial_server_handle_request(bh_modbus_serial_meter_server_t *server,
                                         uint8_t req_unit,
                                         const bh_modbus_pdu_t *req) {
    if (req_unit != server->config.unit_id) {
        /* Other unit addresses on the bus are ignored (no reply). */
        server->stats.ignored_requests++;
        return;
    }
    server->stats.requests++;
    server->request_index++;

    bh_modbus_pdu_t resp = {0};
    (void)bh_modbus_server_handle_pdu(&server->sim->map, req, &resp);
    if ((resp.fc & BH_MODBUS_FC_EXCEPTION_BIT) != 0u) {
        server->stats.exceptions_sent++;
    }

    uint8_t frame[BH_MODBUS_RTU_MAX_ADU];
    size_t frame_len = 0u;
    if (bh_modbus_rtu_encode(req_unit, &resp, frame, sizeof(frame), &frame_len) != BH_MODBUS_OK) {
        return;
    }

    const uint32_t fault_at = (server->config.fault_at_request == 0u)
                                  ? 1u
                                  : server->config.fault_at_request;
    const bool apply_fault = !server->fault_applied &&
                             server->config.fault != BH_MODBUS_SERIAL_FAULT_NONE &&
                             server->request_index == fault_at;
    if (apply_fault) {
        server->fault_applied = true;
        server->stats.fault_events++;
    }

    const uint64_t deadline_ns = bh_modbus_serial_posix_now_ns() + 1000000000ULL;
    const bh_modbus_serial_fault_t fault = apply_fault ? server->config.fault
                                                       : BH_MODBUS_SERIAL_FAULT_NONE;
    switch (fault) {
        case BH_MODBUS_SERIAL_FAULT_DROP:
            return;
        case BH_MODBUS_SERIAL_FAULT_BAD_CRC:
            if (frame_len >= 2u) {
                frame[frame_len - 1u] ^= 0x5Au;
            }
            break;
        case BH_MODBUS_SERIAL_FAULT_TRUNCATE: {
            size_t cut = server->config.truncate_bytes;
            if (cut == 0u) {
                cut = frame_len / 2u;
            }
            if (cut >= frame_len) {
                cut = (frame_len > 0u) ? frame_len - 1u : 0u;
            }
            if (cut > 0u) {
                (void)serial_server_write_all(server, frame, cut, deadline_ns);
            }
            return;
        }
        case BH_MODBUS_SERIAL_FAULT_BAD_UNIT: {
            const uint8_t bad_unit = (uint8_t)(req_unit + 1u);
            if (bh_modbus_rtu_encode(bad_unit, &resp, frame, sizeof(frame), &frame_len) != BH_MODBUS_OK) {
                return;
            }
            break;
        }
        case BH_MODBUS_SERIAL_FAULT_DELAY:
            serial_server_sleep_ns(server->config.fault_delay_ns);
            break;
        case BH_MODBUS_SERIAL_FAULT_CHUNKED: {
            size_t chunk = server->config.chunk_size;
            if (chunk == 0u) {
                chunk = 4u;
            }
            size_t off = 0u;
            while (off < frame_len) {
                size_t n = frame_len - off;
                if (n > chunk) {
                    n = chunk;
                }
                if (serial_server_write_all(server, frame + off, n, deadline_ns) != 0) {
                    return;
                }
                off += n;
                if (off < frame_len) {
                    serial_server_sleep_ns(server->config.fault_delay_ns);
                }
            }
            server->stats.responses_sent++;
            return;
        }
        case BH_MODBUS_SERIAL_FAULT_NONE:
        default:
            break;
    }

    if (serial_server_write_all(server, frame, frame_len, deadline_ns) == 0) {
        server->stats.responses_sent++;
    }
}

static void serial_server_drain_events(bh_modbus_serial_meter_server_t *server) {
    for (;;) {
        uint8_t unit_id = 0u;
        bh_modbus_pdu_t pdu = {0};
        const bh_modbus_status_t st = bh_modbus_rtu_stream_next(&server->stream,
                                                                &unit_id, &pdu);
        if (st == BH_MODBUS_NEED_MORE) {
            return;
        }
        if (st != BH_MODBUS_OK) {
            server->stats.rejected_frames++;
            continue;
        }
        serial_server_handle_request(server, unit_id, &pdu);
    }
}

static int serial_server_poll_timeout_ms(const bh_modbus_serial_meter_server_t *server,
                                         uint64_t now_ns) {
    if (!server->stream.have_last_byte) {
        return 20;
    }
    const uint64_t t35 = server->stream.timing.t35_ns;
    const uint64_t frame_dl = (UINT64_MAX - server->stream.last_byte_ns < t35)
                                  ? UINT64_MAX
                                  : server->stream.last_byte_ns + t35;
    if (frame_dl <= now_ns) {
        return 0;
    }
    const uint64_t remain = frame_dl - now_ns;
    uint64_t ms = (remain + 999999ULL) / 1000000ULL;
    if (ms == 0u) {
        ms = 1u;
    }
    if (ms > 20u) {
        ms = 20u;
    }
    return (int)ms;
}

bh_modbus_status_t bh_modbus_serial_meter_server_init(
    bh_modbus_serial_meter_server_t *server,
    const bh_modbus_serial_server_config_t *config,
    bh_modbus_meter_sim_t *sim) {
    if (!server || !config || !sim) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    memset(server, 0, sizeof(*server));
    server->master_fd = -1;
    server->sim = sim;
    server->config = *config;
    if (server->config.rtu.baud_rate == 0u) {
        server->config.rtu.baud_rate = 9600u;
        server->config.rtu.parity = BH_MODBUS_PARITY_NONE;
        server->config.rtu.stop_bits = 1u;
    }
    if (server->config.unit_id == 0u) {
        server->config.unit_id = 1u;
    }
    const bh_modbus_status_t st = bh_modbus_rtu_stream_init(&server->stream,
                                                            &server->config.rtu);
    if (st != BH_MODBUS_OK) {
        return st;
    }
    int master = -1;
    const bh_modbus_status_t pst = bh_modbus_serial_posix_open_pty(
        server->slave_path, sizeof(server->slave_path), &master);
    if (pst != BH_MODBUS_OK) {
        return pst;
    }
    (void)serial_server_set_nonblocking(master);
    server->master_fd = master;
    return BH_MODBUS_OK;
}

const char *bh_modbus_serial_meter_server_slave_path(
    const bh_modbus_serial_meter_server_t *server) {
    return (server && server->master_fd >= 0) ? server->slave_path : NULL;
}

void bh_modbus_serial_meter_server_run(bh_modbus_serial_meter_server_t *server,
                                       const atomic_bool *stop) {
    if (!server || server->master_fd < 0) {
        return;
    }
    uint8_t rx[BH_MODBUS_RTU_MAX_ADU];
    for (;;) {
        if (stop && atomic_load(stop)) {
            return;
        }
        if (server->config.max_requests > 0u &&
            server->stats.requests >= server->config.max_requests) {
            return;
        }

        uint64_t now_ns = bh_modbus_serial_posix_now_ns();
        (void)bh_modbus_rtu_stream_advance(&server->stream, now_ns);
        serial_server_drain_events(server);

        const int timeout_ms = serial_server_poll_timeout_ms(server, now_ns);
        struct pollfd pfd;
        pfd.fd = server->master_fd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        const int prc = poll(&pfd, 1, timeout_ms);
        now_ns = bh_modbus_serial_posix_now_ns();
        if (prc > 0 && (pfd.revents & POLLIN) != 0) {
            const ssize_t n = read(server->master_fd, rx, sizeof(rx));
            if (n > 0) {
                server->stats.bytes_received += (uint64_t)n;
                if (bh_modbus_rtu_stream_feed(&server->stream, rx, (size_t)n, now_ns) != BH_MODBUS_OK) {
                    continue;
                }
                (void)bh_modbus_rtu_stream_advance(&server->stream, now_ns);
                serial_server_drain_events(server);
            } else if (n < 0 && errno == EIO) {
                /* Slave side closed: wait briefly so the loop stays bounded. */
                serial_server_sleep_ns(2000000ULL);
            }
        } else if (prc > 0 && (pfd.revents & (POLLHUP | POLLERR)) != 0) {
            serial_server_sleep_ns(2000000ULL);
        } else if (prc < 0 && errno != EINTR) {
            return;
        }
    }
}

const bh_modbus_serial_server_stats_t *bh_modbus_serial_meter_server_stats(
    const bh_modbus_serial_meter_server_t *server) {
    return server ? &server->stats : NULL;
}

void bh_modbus_serial_meter_server_close(bh_modbus_serial_meter_server_t *server) {
    if (!server) {
        return;
    }
    if (server->master_fd >= 0) {
        (void)close(server->master_fd);
        server->master_fd = -1;
    }
}
