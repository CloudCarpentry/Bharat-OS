#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 600
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE 1
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "modbus_serial_posix.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static void serial_set_error(bh_modbus_serial_posix_t *ctx, bh_modbus_serial_error_t err) {
    ctx->last_error = err;
}

uint64_t bh_modbus_serial_posix_now_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0u;
    }
    return ((uint64_t)ts.tv_sec * 1000000000ULL) + (uint64_t)ts.tv_nsec;
}

static void serial_wait_delay(uint64_t delay_ns) {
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

/* Wait until fd is ready for events or deadline_ns passes.
 * Returns 1 ready (including HUP/ERR to let the caller read/observe), 0
 * timeout, -1 error. Handles EINTR by recomputing the remaining interval. */
static int serial_wait_fd(int fd, short events, uint64_t deadline_ns) {
    for (;;) {
        const uint64_t now = bh_modbus_serial_posix_now_ns();
        if (now >= deadline_ns) {
            return 0;
        }
        const uint64_t remain_ns = deadline_ns - now;
        uint64_t ms = (remain_ns + 999999ULL) / 1000000ULL;
        if (ms > (uint64_t)INT_MAX) {
            ms = (uint64_t)INT_MAX;
        }
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = events;
        pfd.revents = 0;
        const int rc = poll(&pfd, 1, (int)ms);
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

static int serial_baud_constant(uint32_t baud) {
    switch (baud) {
        case 1200u: return B1200;
        case 2400u: return B2400;
        case 4800u: return B4800;
        case 9600u: return B9600;
        case 19200u: return B19200;
        case 38400u: return B38400;
        case 57600u: return B57600;
        case 115200u: return B115200;
        case 230400u: return B230400;
#ifdef B460800
        case 460800u: return B460800;
#endif
#ifdef B921600
        case 921600u: return B921600;
#endif
#ifdef B1000000
        case 1000000u: return B1000000;
#endif
#ifdef B2000000
        case 2000000u: return B2000000;
#endif
#ifdef B4000000
        case 4000000u: return B4000000;
#endif
        default: return -1;
    }
}

static int serial_set_nonblocking(int fd) {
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

static int serial_configure(bh_modbus_serial_posix_t *ctx, int fd) {
    const int speed = serial_baud_constant(ctx->config.rtu.baud_rate);
    if (speed < 0) {
        serial_set_error(ctx, BH_MODBUS_SERIAL_ERR_BAUD_UNSUPPORTED);
        return -1;
    }
    struct termios tio;
    if (tcgetattr(fd, &tio) != 0) {
        serial_set_error(ctx, BH_MODBUS_SERIAL_ERR_TERMIOS);
        return -1;
    }
    /* Raw 8-bit mode, no echo, no canonical processing, no signals. */
    tio.c_iflag &= ~(tcflag_t)(IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR |
                               IGNCR | ICRNL | IXON | IXOFF | IXANY);
    tio.c_oflag &= ~(tcflag_t)OPOST;
    tio.c_lflag &= ~(tcflag_t)(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
    tio.c_cflag &= ~(tcflag_t)(CSIZE | PARENB | PARODD | CSTOPB);
#ifdef CRTSCTS
    tio.c_cflag &= ~(tcflag_t)CRTSCTS;
#endif
    tio.c_cflag |= (tcflag_t)(CS8 | CLOCAL | CREAD);
    if (ctx->config.rtu.parity == BH_MODBUS_PARITY_ODD) {
        tio.c_cflag |= (tcflag_t)(PARENB | PARODD);
    } else if (ctx->config.rtu.parity == BH_MODBUS_PARITY_EVEN) {
        tio.c_cflag |= (tcflag_t)PARENB;
    }
    if (ctx->config.rtu.stop_bits == 2u) {
        tio.c_cflag |= (tcflag_t)CSTOPB;
    }
    tio.c_cc[VMIN] = 0;
    tio.c_cc[VTIME] = 0;
    if (cfsetispeed(&tio, speed) != 0 || cfsetospeed(&tio, speed) != 0) {
        serial_set_error(ctx, BH_MODBUS_SERIAL_ERR_TERMIOS);
        return -1;
    }
    if (tcsetattr(fd, TCSANOW, &tio) != 0) {
        serial_set_error(ctx, BH_MODBUS_SERIAL_ERR_TERMIOS);
        return -1;
    }
    (void)tcflush(fd, TCIOFLUSH);
    return 0;
}

static void serial_close_fd(bh_modbus_serial_posix_t *ctx) {
    if (ctx->fd >= 0) {
        (void)close(ctx->fd);
        ctx->fd = -1;
    }
    if (ctx->is_open) {
        ctx->disconnects++;
    }
    ctx->is_open = false;
}

static int serial_open_once(bh_modbus_serial_posix_t *ctx, uint64_t deadline_ns) {
    (void)deadline_ns;
    int fd;
    do {
        fd = open(ctx->device_path, O_RDWR | O_NOCTTY | O_NONBLOCK);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        serial_set_error(ctx, BH_MODBUS_SERIAL_ERR_OPEN);
        return -1;
    }
    if (serial_set_nonblocking(fd) != 0) {
        (void)close(fd);
        serial_set_error(ctx, BH_MODBUS_SERIAL_ERR_OPEN);
        return -1;
    }
    if (serial_configure(ctx, fd) != 0) {
        (void)close(fd);
        return -1;
    }
    ctx->fd = fd;
    ctx->is_open = true;
    ctx->ever_opened = true;
    ctx->eof = false;
    ctx->opens++;
    return 0;
}

static int serial_open_with_retries(bh_modbus_serial_posix_t *ctx, uint64_t deadline_ns) {
    uint32_t attempts = ctx->config.max_open_attempts;
    if (attempts == 0u) {
        attempts = 1u;
    }
    bh_modbus_serial_error_t last = BH_MODBUS_SERIAL_ERR_OPEN;
    for (uint32_t i = 0; i < attempts; i++) {
        const uint64_t now = bh_modbus_serial_posix_now_ns();
        if (now >= deadline_ns) {
            serial_set_error(ctx, BH_MODBUS_SERIAL_ERR_TIMEOUT);
            return -1;
        }
        ctx->open_attempts++;
        if (ctx->ever_opened) {
            ctx->reopen_attempts++;
        }
        if (serial_open_once(ctx, deadline_ns) == 0) {
            serial_set_error(ctx, BH_MODBUS_SERIAL_OK);
            return 0;
        }
        last = ctx->last_error;
        if (i + 1u < attempts) {
            const uint64_t now2 = bh_modbus_serial_posix_now_ns();
            if (now2 >= deadline_ns) {
                break;
            }
            uint64_t delay_dl = now2 + ctx->config.reopen_delay_ns;
            if (delay_dl < now2 || delay_dl > deadline_ns) {
                delay_dl = deadline_ns;
            }
            serial_wait_delay(delay_dl - now2);
        }
    }
    serial_set_error(ctx, last);
    return -1;
}

static int serial_ensure_open(bh_modbus_serial_posix_t *ctx, uint64_t deadline_ns) {
    if (ctx->is_open) {
        return 0;
    }
    return serial_open_with_retries(ctx, deadline_ns);
}

static int serial_write_common(bh_modbus_serial_posix_t *ctx,
                               const uint8_t *buf,
                               size_t len,
                               uint64_t deadline_ns) {
    if (!ctx || (!buf && len > 0u)) {
        return -1;
    }
    if (len == 0u) {
        return 0;
    }
    if (bh_modbus_serial_posix_now_ns() >= deadline_ns) {
        serial_set_error(ctx, BH_MODBUS_SERIAL_ERR_TIMEOUT);
        return -1;
    }
    if (serial_ensure_open(ctx, deadline_ns) != 0) {
        return -1;
    }

    size_t total = 0u;
    while (total < len) {
        const ssize_t n = write(ctx->fd, buf + total, len - total);
        if (n > 0) {
            total += (size_t)n;
            ctx->bytes_sent += (uint64_t)n;
            continue;
        }
        if (n == 0) {
            serial_close_fd(ctx);
            serial_set_error(ctx, BH_MODBUS_SERIAL_ERR_IO);
            return -1;
        }
        if (errno == EINTR) {
            continue;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            const int wr = serial_wait_fd(ctx->fd, POLLOUT, deadline_ns);
            if (wr == 1) {
                continue;
            }
            /* Send timeout leaves line state ambiguous: close so the next
             * transaction reopens a clean descriptor. */
            serial_close_fd(ctx);
            ctx->send_timeouts++;
            serial_set_error(ctx, (wr == 0) ? BH_MODBUS_SERIAL_ERR_TIMEOUT : BH_MODBUS_SERIAL_ERR_IO);
            return -1;
        }
        serial_close_fd(ctx);
        if (errno == EIO || errno == ENXIO || errno == EBADF || errno == EPIPE) {
            ctx->eof = true;
            serial_set_error(ctx, BH_MODBUS_SERIAL_ERR_DISCONNECTED);
        } else {
            serial_set_error(ctx, BH_MODBUS_SERIAL_ERR_IO);
        }
        return -1;
    }
    serial_set_error(ctx, BH_MODBUS_SERIAL_OK);
    return 0;
}

static int serial_send_deadline_cb(void *vctx,
                                   const uint8_t *buf,
                                   size_t len,
                                   uint64_t deadline_ns) {
    bh_modbus_serial_posix_t *ctx = (bh_modbus_serial_posix_t *)vctx;
    if (!ctx) {
        return -1;
    }
    return serial_write_common(ctx, buf, len, deadline_ns);
}

static int serial_send_legacy_cb(void *vctx, const uint8_t *buf, size_t len) {
    bh_modbus_serial_posix_t *ctx = (bh_modbus_serial_posix_t *)vctx;
    if (!ctx) {
        return -1;
    }
    const uint64_t now = bh_modbus_serial_posix_now_ns();
    uint64_t deadline = now + ctx->config.default_io_timeout_ns;
    if (deadline < now) {
        deadline = UINT64_MAX;
    }
    return serial_write_common(ctx, buf, len, deadline);
}

static int serial_recv_cb(void *vctx,
                          uint8_t *buf,
                          size_t max_len,
                          size_t *out_len,
                          uint64_t deadline_ns) {
    bh_modbus_serial_posix_t *ctx = (bh_modbus_serial_posix_t *)vctx;
    if (!ctx || !out_len || (!buf && max_len > 0u)) {
        return -1;
    }
    *out_len = 0u;
    if (max_len == 0u) {
        return 0;
    }
    if (bh_modbus_serial_posix_now_ns() >= deadline_ns) {
        ctx->receive_timeouts++;
        serial_set_error(ctx, BH_MODBUS_SERIAL_ERR_TIMEOUT);
        return -1;
    }
    if (serial_ensure_open(ctx, deadline_ns) != 0) {
        return -1;
    }

    for (;;) {
        if (bh_modbus_serial_posix_now_ns() >= deadline_ns) {
            /* Receive timeout is normal between RTU frames: keep the port
             * open so the next poll continues on the same serial line. */
            ctx->receive_timeouts++;
            serial_set_error(ctx, BH_MODBUS_SERIAL_ERR_TIMEOUT);
            return -1;
        }
        const ssize_t n = read(ctx->fd, buf, max_len);
        if (n > 0) {
            *out_len = (size_t)n;
            ctx->bytes_received += (uint64_t)n;
            serial_set_error(ctx, BH_MODBUS_SERIAL_OK);
            return 0;
        }
        if (n == 0) {
            /* PTY/serial EOF (peer closed). */
            ctx->eof = true;
            serial_close_fd(ctx);
            serial_set_error(ctx, BH_MODBUS_SERIAL_ERR_EOF);
            return -1;
        }
        if (errno == EINTR) {
            continue;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            const int wr = serial_wait_fd(ctx->fd, POLLIN, deadline_ns);
            if (wr == 1) {
                continue;
            }
            if (wr == 0) {
                ctx->receive_timeouts++;
                serial_set_error(ctx, BH_MODBUS_SERIAL_ERR_TIMEOUT);
                return -1;
            }
            serial_close_fd(ctx);
            serial_set_error(ctx, BH_MODBUS_SERIAL_ERR_IO);
            return -1;
        }
        serial_close_fd(ctx);
        if (errno == EIO || errno == ENXIO || errno == EBADF) {
            ctx->eof = true;
            serial_set_error(ctx, BH_MODBUS_SERIAL_ERR_EOF);
        } else {
            serial_set_error(ctx, BH_MODBUS_SERIAL_ERR_IO);
        }
        return -1;
    }
}

static void serial_session_invalidate_cb(void *vctx) {
    bh_modbus_serial_posix_invalidate((bh_modbus_serial_posix_t *)vctx);
}

static uint64_t serial_now_cb(void *vctx) {
    (void)vctx;
    return bh_modbus_serial_posix_now_ns();
}

bh_modbus_status_t bh_modbus_serial_posix_init(bh_modbus_serial_posix_t *ctx,
                                               const bh_modbus_serial_config_t *config) {
    if (!ctx || !config || !config->device_path || config->device_path[0] == '\0') {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    const size_t path_len = strlen(config->device_path);
    if (path_len >= BH_MODBUS_SERIAL_PATH_MAX) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    bh_modbus_rtu_timing_t timing;
    if (bh_modbus_rtu_timing(&config->rtu, &timing) != BH_MODBUS_OK) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    memset(ctx, 0, sizeof(*ctx));
    ctx->fd = -1;
    ctx->config = *config;
    memcpy(ctx->device_path, config->device_path, path_len + 1u);
    ctx->config.device_path = ctx->device_path;
    if (ctx->config.default_io_timeout_ns == 0u) {
        ctx->config.default_io_timeout_ns = 1000000000ULL;
    }
    if (ctx->config.max_open_attempts == 0u) {
        ctx->config.max_open_attempts = 1u;
    }
    ctx->last_error = BH_MODBUS_SERIAL_OK;
    return BH_MODBUS_OK;
}

void bh_modbus_serial_posix_fill_transport(bh_modbus_serial_posix_t *ctx,
                                           bh_modbus_transport_t *out_transport) {
    if (!out_transport) {
        return;
    }
    memset(out_transport, 0, sizeof(*out_transport));
    out_transport->send = serial_send_legacy_cb;
    out_transport->recv = serial_recv_cb;
    out_transport->now_ns = serial_now_cb;
    out_transport->ctx = ctx;
    out_transport->send_deadline = serial_send_deadline_cb;
    out_transport->session_invalidate = serial_session_invalidate_cb;
}

void bh_modbus_serial_posix_close(bh_modbus_serial_posix_t *ctx) {
    if (!ctx) {
        return;
    }
    serial_close_fd(ctx);
    ctx->eof = false;
}

void bh_modbus_serial_posix_invalidate(bh_modbus_serial_posix_t *ctx) {
    if (!ctx) {
        return;
    }
    const bool had_diagnostic = ctx->eof || ctx->last_error != BH_MODBUS_SERIAL_OK;
    serial_close_fd(ctx);
    if (!had_diagnostic) {
        serial_set_error(ctx, BH_MODBUS_SERIAL_ERR_DISCONNECTED);
    }
}

bh_modbus_serial_error_t bh_modbus_serial_posix_last_error(const bh_modbus_serial_posix_t *ctx) {
    return ctx ? ctx->last_error : BH_MODBUS_SERIAL_ERR_INVALID_ARG;
}

const char *bh_modbus_serial_posix_error_name(bh_modbus_serial_error_t error) {
    switch (error) {
        case BH_MODBUS_SERIAL_OK: return "OK";
        case BH_MODBUS_SERIAL_ERR_INVALID_ARG: return "INVALID_ARG";
        case BH_MODBUS_SERIAL_ERR_OPEN: return "OPEN";
        case BH_MODBUS_SERIAL_ERR_TERMIOS: return "TERMIOS";
        case BH_MODBUS_SERIAL_ERR_BAUD_UNSUPPORTED: return "BAUD_UNSUPPORTED";
        case BH_MODBUS_SERIAL_ERR_TIMEOUT: return "TIMEOUT";
        case BH_MODBUS_SERIAL_ERR_EOF: return "EOF";
        case BH_MODBUS_SERIAL_ERR_DISCONNECTED: return "DISCONNECTED";
        case BH_MODBUS_SERIAL_ERR_REOPEN_EXHAUSTED: return "REOPEN_EXHAUSTED";
        case BH_MODBUS_SERIAL_ERR_IO: return "IO";
        case BH_MODBUS_SERIAL_ERR_DEADLINE: return "DEADLINE";
        default: return "UNKNOWN";
    }
}

bool bh_modbus_serial_posix_is_open(const bh_modbus_serial_posix_t *ctx) {
    return ctx && ctx->is_open;
}

bool bh_modbus_serial_posix_eof(const bh_modbus_serial_posix_t *ctx) {
    return ctx && ctx->eof;
}

int bh_modbus_serial_posix_fd(const bh_modbus_serial_posix_t *ctx) {
    return ctx ? ctx->fd : -1;
}

bh_modbus_status_t bh_modbus_serial_posix_open_pty(char *slave_path,
                                                   size_t slave_path_cap,
                                                   int *out_master_fd) {
    if (!slave_path || slave_path_cap == 0u || !out_master_fd) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    int master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master < 0) {
        return BH_MODBUS_ERR_TRANSPORT;
    }
    if (grantpt(master) != 0 || unlockpt(master) != 0) {
        (void)close(master);
        return BH_MODBUS_ERR_TRANSPORT;
    }
    const char *name = ptsname(master);
    if (!name) {
        (void)close(master);
        return BH_MODBUS_ERR_TRANSPORT;
    }
    const size_t len = strlen(name);
    if (len >= slave_path_cap) {
        (void)close(master);
        return BH_MODBUS_ERR_BUFFER_TOO_SMALL;
    }
    memcpy(slave_path, name, len + 1u);
    *out_master_fd = master;
    return BH_MODBUS_OK;
}
