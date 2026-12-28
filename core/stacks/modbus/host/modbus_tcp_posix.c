#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "modbus_tcp_posix.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#ifndef IN6_IS_ADDR_LOOPBACK
#define IN6_IS_ADDR_LOOPBACK(a) 0
#endif

static void posix_set_error(bh_modbus_posix_t *ctx, bh_modbus_posix_error_t err) {
    ctx->last_error = err;
}

static int posix_set_nonblocking(int fd) {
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

static bool posix_is_disconnect_errno(int err) {
    return err == EPIPE || err == ECONNRESET || err == ENOTCONN ||
           err == ECONNABORTED || err == EBADF;
}

uint64_t bh_modbus_posix_now_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0u;
    }
    return ((uint64_t)ts.tv_sec * 1000000000ULL) + (uint64_t)ts.tv_nsec;
}

static void posix_close_socket(bh_modbus_posix_t *ctx) {
    if (ctx->fd >= 0) {
        (void)close(ctx->fd);
        ctx->fd = -1;
    }
    if (ctx->connected) {
        ctx->disconnects++;
    }
    ctx->connected = false;
}

/* Wait until fd is ready for events or deadline_ns passes.
 * Returns 1 ready, 0 timeout, -1 error. Handles EINTR by recomputing the
 * remaining monotonic interval. */
static int posix_wait_fd(int fd, short events, uint64_t deadline_ns) {
    for (;;) {
        const uint64_t now = bh_modbus_posix_now_ns();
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

static void posix_wait_delay(uint64_t deadline_ns) {
    const uint64_t now = bh_modbus_posix_now_ns();
    if (now >= deadline_ns) {
        return;
    }
    struct timespec ts;
    ts.tv_sec = (time_t)(deadline_ns / 1000000000ULL);
    ts.tv_nsec = (long)(deadline_ns % 1000000000ULL);
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR) {
        /* Retry until the absolute deadline. */
    }
}

static bh_modbus_posix_error_t posix_connect_errno(int err) {
    switch (err) {
        case ECONNREFUSED:
            return BH_MODBUS_POSIX_ERR_CONNECT_REFUSED;
        case ETIMEDOUT:
            return BH_MODBUS_POSIX_ERR_CONNECT_TIMEOUT;
        default:
            return BH_MODBUS_POSIX_ERR_CONNECT_FAILED;
    }
}

static int posix_connect_once(bh_modbus_posix_t *ctx, uint64_t deadline_ns) {
    const int family = ctx->addr.ss_family;
    int fd = socket(family, SOCK_STREAM, 0);
    if (fd < 0) {
        posix_set_error(ctx, BH_MODBUS_POSIX_ERR_SOCKET);
        return -1;
    }
    if (ctx->config.send_buffer_bytes > 0) {
        const int sz = ctx->config.send_buffer_bytes;
        (void)setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sz, sizeof(sz));
    }
    if (posix_set_nonblocking(fd) != 0) {
        (void)close(fd);
        posix_set_error(ctx, BH_MODBUS_POSIX_ERR_SOCKET);
        return -1;
    }

    int rc;
    do {
        rc = connect(fd, (const struct sockaddr *)&ctx->addr, ctx->addr_len);
    } while (rc < 0 && errno == EINTR);
    if (rc < 0 && errno != EINPROGRESS && errno != EWOULDBLOCK && errno != EALREADY) {
        const bh_modbus_posix_error_t err = posix_connect_errno(errno);
        (void)close(fd);
        posix_set_error(ctx, err);
        return -1;
    }
    if (rc < 0) {
        const int wr = posix_wait_fd(fd, POLLOUT, deadline_ns);
        if (wr == 0) {
            (void)close(fd);
            posix_set_error(ctx, BH_MODBUS_POSIX_ERR_CONNECT_TIMEOUT);
            return -1;
        }
        if (wr < 0) {
            (void)close(fd);
            posix_set_error(ctx, BH_MODBUS_POSIX_ERR_CONNECT_FAILED);
            return -1;
        }
        int so_error = 0;
        socklen_t len = sizeof(so_error);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_error, &len) != 0) {
            (void)close(fd);
            posix_set_error(ctx, BH_MODBUS_POSIX_ERR_CONNECT_FAILED);
            return -1;
        }
        if (so_error != 0) {
            const bh_modbus_posix_error_t err = posix_connect_errno(so_error);
            (void)close(fd);
            posix_set_error(ctx, err);
            return -1;
        }
    }

    ctx->fd = fd;
    ctx->connected = true;
    ctx->ever_connected = true;
    ctx->eof = false;
    ctx->connections++;
    return 0;
}

static int posix_connect_with_retries(bh_modbus_posix_t *ctx,
                                      uint64_t deadline_ns,
                                      bool is_reconnect) {
    uint32_t attempts = is_reconnect ? ctx->config.max_reconnect_attempts
                                     : ctx->config.max_connect_attempts;
    if (attempts == 0u) {
        posix_set_error(ctx, BH_MODBUS_POSIX_ERR_RECONNECT_EXHAUSTED);
        return -1;
    }
    bh_modbus_posix_error_t last = BH_MODBUS_POSIX_ERR_CONNECT_FAILED;
    for (uint32_t i = 0; i < attempts; i++) {
        const uint64_t now = bh_modbus_posix_now_ns();
        if (now >= deadline_ns) {
            posix_set_error(ctx, BH_MODBUS_POSIX_ERR_CONNECT_TIMEOUT);
            return -1;
        }
        uint64_t attempt_deadline = now + ctx->config.connect_timeout_ns;
        if (attempt_deadline < now || attempt_deadline > deadline_ns) {
            attempt_deadline = deadline_ns;
        }
        ctx->connect_attempts++;
        if (is_reconnect) {
            ctx->reconnect_attempts++;
        }
        if (posix_connect_once(ctx, attempt_deadline) == 0) {
            posix_set_error(ctx, BH_MODBUS_POSIX_OK);
            return 0;
        }
        last = ctx->last_error;
        if (i + 1u < attempts) {
            const uint64_t now2 = bh_modbus_posix_now_ns();
            if (now2 >= deadline_ns) {
                break;
            }
            uint64_t delay_deadline = now2 + ctx->config.retry_delay_ns;
            if (delay_deadline < now2 || delay_deadline > deadline_ns) {
                delay_deadline = deadline_ns;
            }
            posix_wait_delay(delay_deadline);
        }
    }
    posix_set_error(ctx, is_reconnect ? BH_MODBUS_POSIX_ERR_RECONNECT_EXHAUSTED : last);
    return -1;
}

static int posix_ensure_connected(bh_modbus_posix_t *ctx, uint64_t deadline_ns) {
    if (ctx->connected) {
        return 0;
    }
    return posix_connect_with_retries(ctx, deadline_ns, ctx->ever_connected);
}

bh_modbus_status_t bh_modbus_posix_init(bh_modbus_posix_t *ctx,
                                        const bh_modbus_posix_config_t *config) {
    if (!ctx || !config) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    if (config->port == 0u) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    memset(ctx, 0, sizeof(*ctx));
    ctx->fd = -1;
    ctx->config = *config;
    ctx->config.host = NULL; /* sockaddr is copied below; do not retain caller memory */
    if (ctx->config.connect_timeout_ns == 0u) {
        ctx->config.connect_timeout_ns = 500000000ULL;
    }
    if (ctx->config.default_io_timeout_ns == 0u) {
        ctx->config.default_io_timeout_ns = 1000000000ULL;
    }
    if (ctx->config.max_connect_attempts == 0u) {
        ctx->config.max_connect_attempts = 1u;
    }

    char port_buf[16];
    const uint16_t port = config->port;
    /* Manual decimal format avoids libc printf dependency variability. */
    size_t pos = 0u;
    char tmp[8];
    size_t tmp_len = 0u;
    uint16_t v = port;
    do {
        tmp[tmp_len++] = (char)('0' + (v % 10u));
        v = (uint16_t)(v / 10u);
    } while (v > 0u && tmp_len < sizeof(tmp));
    while (tmp_len > 0u) {
        port_buf[pos++] = tmp[--tmp_len];
    }
    port_buf[pos] = '\0';

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    hints.ai_flags = AI_NUMERICSERV;

    struct addrinfo *res = NULL;
    const char *host = (config->host && config->host[0] != '\0') ? config->host : "127.0.0.1";
    const int gai = getaddrinfo(host, port_buf, &hints, &res);
    if (gai != 0 || !res) {
        posix_set_error(ctx, BH_MODBUS_POSIX_ERR_RESOLVE);
        return BH_MODBUS_ERR_TRANSPORT;
    }

    const struct addrinfo *chosen = NULL;
    for (const struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        bool loopback = false;
        if (ai->ai_family == AF_INET && ai->ai_addrlen >= sizeof(struct sockaddr_in)) {
            const struct sockaddr_in *in = (const struct sockaddr_in *)ai->ai_addr;
            const uint32_t be = in->sin_addr.s_addr;
            loopback = ((ntohl(be) >> 24) == 127u);
        } else if (ai->ai_family == AF_INET6 && ai->ai_addrlen >= sizeof(struct sockaddr_in6)) {
            const struct sockaddr_in6 *in6 = (const struct sockaddr_in6 *)ai->ai_addr;
            loopback = IN6_IS_ADDR_LOOPBACK(&in6->sin6_addr) != 0;
        }
        if (!loopback && !config->allow_non_loopback) {
            continue;
        }
        if (ai->ai_addrlen > sizeof(ctx->addr)) {
            continue;
        }
        memcpy(&ctx->addr, ai->ai_addr, ai->ai_addrlen);
        ctx->addr_len = (socklen_t)ai->ai_addrlen;
        chosen = ai;
        break;
    }
    freeaddrinfo(res);
    if (!chosen) {
        posix_set_error(ctx, config->allow_non_loopback ? BH_MODBUS_POSIX_ERR_RESOLVE
                                                        : BH_MODBUS_POSIX_ERR_LOOPBACK_REQUIRED);
        return config->allow_non_loopback ? BH_MODBUS_ERR_TRANSPORT : BH_MODBUS_ERR_INVALID_ARG;
    }
    posix_set_error(ctx, BH_MODBUS_POSIX_OK);
    return BH_MODBUS_OK;
}

void bh_modbus_posix_close(bh_modbus_posix_t *ctx) {
    if (!ctx) {
        return;
    }
    posix_close_socket(ctx);
    ctx->eof = false;
}

void bh_modbus_posix_invalidate(bh_modbus_posix_t *ctx) {
    if (!ctx) {
        return;
    }
    const bool had_diagnostic = ctx->eof || ctx->last_error != BH_MODBUS_POSIX_OK;
    posix_close_socket(ctx);
    /* Keep the failure diagnostic (for example EOF or TIMEOUT) visible until
     * a later reconnect succeeds, rather than overwriting it. */
    if (!had_diagnostic) {
        posix_set_error(ctx, BH_MODBUS_POSIX_ERR_DISCONNECTED);
    }
}

static uint64_t posix_now_cb(void *vctx) {
    (void)vctx;
    return bh_modbus_posix_now_ns();
}

static int posix_send_common(bh_modbus_posix_t *ctx,
                             const uint8_t *buf,
                             size_t len,
                             uint64_t deadline_ns) {
    if (!ctx || (!buf && len > 0u)) {
        return -1;
    }
    if (len == 0u) {
        return 0;
    }
    if (bh_modbus_posix_now_ns() >= deadline_ns) {
        posix_set_error(ctx, BH_MODBUS_POSIX_ERR_TIMEOUT);
        return -1;
    }
    if (posix_ensure_connected(ctx, deadline_ns) != 0) {
        return -1;
    }

    size_t total = 0u;
    bool retried = false;
    while (total < len) {
        if (bh_modbus_posix_now_ns() >= deadline_ns) {
            posix_close_socket(ctx);
            posix_set_error(ctx, BH_MODBUS_POSIX_ERR_TIMEOUT);
            return -1;
        }
        const ssize_t n = send(ctx->fd, buf + total, len - total, MSG_NOSIGNAL);
        if (n > 0) {
            total += (size_t)n;
            ctx->bytes_sent += (uint64_t)n;
            continue;
        }
        if (n == 0) {
            posix_close_socket(ctx);
            posix_set_error(ctx, BH_MODBUS_POSIX_ERR_IO);
            return -1;
        }
        if (errno == EINTR) {
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            const int wr = posix_wait_fd(ctx->fd, POLLOUT, deadline_ns);
            if (wr == 0) {
                posix_close_socket(ctx);
                posix_set_error(ctx, BH_MODBUS_POSIX_ERR_TIMEOUT);
                return -1;
            }
            if (wr < 0) {
                posix_close_socket(ctx);
                posix_set_error(ctx, BH_MODBUS_POSIX_ERR_IO);
                return -1;
            }
            continue;
        }
        const int err = errno;
        /* No bytes accepted yet: a stale connection can be retried once on a
         * fresh connection within the same transaction deadline. */
        if (total == 0u && !retried && ctx->ever_connected &&
            ctx->config.max_reconnect_attempts > 0u && posix_is_disconnect_errno(err)) {
            retried = true;
            posix_close_socket(ctx);
            if (posix_ensure_connected(ctx, deadline_ns) != 0) {
                return -1;
            }
            continue;
        }
        posix_close_socket(ctx);
        posix_set_error(ctx, posix_is_disconnect_errno(err) ? BH_MODBUS_POSIX_ERR_DISCONNECTED
                                                             : BH_MODBUS_POSIX_ERR_IO);
        return -1;
    }
    posix_set_error(ctx, BH_MODBUS_POSIX_OK);
    return 0;
}

static int posix_send_deadline_cb(void *vctx,
                                  const uint8_t *buf,
                                  size_t len,
                                  uint64_t deadline_ns) {
    bh_modbus_posix_t *ctx = (bh_modbus_posix_t *)vctx;
    if (!ctx) {
        return -1;
    }
    return posix_send_common(ctx, buf, len, deadline_ns);
}

static int posix_send_legacy_cb(void *vctx, const uint8_t *buf, size_t len) {
    bh_modbus_posix_t *ctx = (bh_modbus_posix_t *)vctx;
    if (!ctx) {
        return -1;
    }
    uint64_t deadline = bh_modbus_posix_now_ns() + ctx->config.default_io_timeout_ns;
    if (deadline < ctx->config.default_io_timeout_ns) {
        deadline = UINT64_MAX;
    }
    return posix_send_common(ctx, buf, len, deadline);
}

static int posix_recv_cb(void *vctx,
                         uint8_t *buf,
                         size_t max_len,
                         size_t *out_len,
                         uint64_t deadline_ns) {
    bh_modbus_posix_t *ctx = (bh_modbus_posix_t *)vctx;
    if (!ctx || !out_len || (!buf && max_len > 0u)) {
        return -1;
    }
    *out_len = 0u;
    if (max_len == 0u) {
        return 0;
    }
    if (bh_modbus_posix_now_ns() >= deadline_ns) {
        posix_set_error(ctx, BH_MODBUS_POSIX_ERR_TIMEOUT);
        return -1;
    }
    if (posix_ensure_connected(ctx, deadline_ns) != 0) {
        return -1;
    }

    for (;;) {
        if (bh_modbus_posix_now_ns() >= deadline_ns) {
            /* Timeout leaves unread response bytes in the socket: close it so
             * the next transaction starts on a clean connection. */
            posix_close_socket(ctx);
            posix_set_error(ctx, BH_MODBUS_POSIX_ERR_TIMEOUT);
            return -1;
        }
        const ssize_t n = recv(ctx->fd, buf, max_len, 0);
        if (n > 0) {
            *out_len = (size_t)n;
            ctx->bytes_received += (uint64_t)n;
            posix_set_error(ctx, BH_MODBUS_POSIX_OK);
            return 0;
        }
        if (n == 0) {
            ctx->eof = true;
            posix_close_socket(ctx);
            posix_set_error(ctx, BH_MODBUS_POSIX_ERR_EOF);
            return -1;
        }
        if (errno == EINTR) {
            continue;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            const int wr = posix_wait_fd(ctx->fd, POLLIN, deadline_ns);
            if (wr == 0) {
                posix_close_socket(ctx);
                posix_set_error(ctx, BH_MODBUS_POSIX_ERR_TIMEOUT);
                return -1;
            }
            if (wr < 0) {
                posix_close_socket(ctx);
                posix_set_error(ctx, BH_MODBUS_POSIX_ERR_IO);
                return -1;
            }
            continue;
        }
        const int err = errno;
        posix_close_socket(ctx);
        posix_set_error(ctx, posix_is_disconnect_errno(err) ? BH_MODBUS_POSIX_ERR_DISCONNECTED
                                                             : BH_MODBUS_POSIX_ERR_IO);
        return -1;
    }
}

static void posix_session_invalidate_cb(void *vctx) {
    bh_modbus_posix_invalidate((bh_modbus_posix_t *)vctx);
}

void bh_modbus_posix_fill_transport(bh_modbus_posix_t *ctx,
                                    bh_modbus_transport_t *out_transport) {
    if (!out_transport) {
        return;
    }
    memset(out_transport, 0, sizeof(*out_transport));
    out_transport->send = posix_send_legacy_cb;
    out_transport->recv = posix_recv_cb;
    out_transport->now_ns = posix_now_cb;
    out_transport->ctx = ctx;
    out_transport->send_deadline = posix_send_deadline_cb;
    out_transport->session_invalidate = posix_session_invalidate_cb;
}

bh_modbus_posix_error_t bh_modbus_posix_last_error(const bh_modbus_posix_t *ctx) {
    return ctx ? ctx->last_error : BH_MODBUS_POSIX_ERR_INVALID_ARG;
}

const char *bh_modbus_posix_error_name(bh_modbus_posix_error_t error) {
    switch (error) {
        case BH_MODBUS_POSIX_OK: return "OK";
        case BH_MODBUS_POSIX_ERR_INVALID_ARG: return "INVALID_ARG";
        case BH_MODBUS_POSIX_ERR_LOOPBACK_REQUIRED: return "LOOPBACK_REQUIRED";
        case BH_MODBUS_POSIX_ERR_RESOLVE: return "RESOLVE";
        case BH_MODBUS_POSIX_ERR_SOCKET: return "SOCKET";
        case BH_MODBUS_POSIX_ERR_CONNECT_TIMEOUT: return "CONNECT_TIMEOUT";
        case BH_MODBUS_POSIX_ERR_CONNECT_REFUSED: return "CONNECT_REFUSED";
        case BH_MODBUS_POSIX_ERR_CONNECT_FAILED: return "CONNECT_FAILED";
        case BH_MODBUS_POSIX_ERR_TIMEOUT: return "TIMEOUT";
        case BH_MODBUS_POSIX_ERR_EOF: return "EOF";
        case BH_MODBUS_POSIX_ERR_DISCONNECTED: return "DISCONNECTED";
        case BH_MODBUS_POSIX_ERR_RECONNECT_EXHAUSTED: return "RECONNECT_EXHAUSTED";
        case BH_MODBUS_POSIX_ERR_IO: return "IO";
        case BH_MODBUS_POSIX_ERR_DEADLINE: return "DEADLINE";
        default: return "UNKNOWN";
    }
}

bool bh_modbus_posix_is_connected(const bh_modbus_posix_t *ctx) {
    return ctx && ctx->connected;
}

bool bh_modbus_posix_eof(const bh_modbus_posix_t *ctx) {
    return ctx && ctx->eof;
}

int bh_modbus_posix_fd(const bh_modbus_posix_t *ctx) {
    return ctx ? ctx->fd : -1;
}

bh_modbus_status_t bh_modbus_posix_listener_init(bh_modbus_posix_listener_t *listener,
                                                 uint16_t port,
                                                 uint16_t *out_port) {
    if (!listener) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    listener->fd = -1;
    listener->port = 0u;
    listener->last_error = BH_MODBUS_POSIX_ERR_INVALID_ARG;

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        listener->last_error = BH_MODBUS_POSIX_ERR_SOCKET;
        return BH_MODBUS_ERR_TRANSPORT;
    }
    int one = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    if (posix_set_nonblocking(fd) != 0) {
        (void)close(fd);
        listener->last_error = BH_MODBUS_POSIX_ERR_SOCKET;
        return BH_MODBUS_ERR_TRANSPORT;
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    if (bind(fd, (const struct sockaddr *)&addr, sizeof(addr)) != 0) {
        (void)close(fd);
        listener->last_error = BH_MODBUS_POSIX_ERR_IO;
        return BH_MODBUS_ERR_TRANSPORT;
    }
    if (listen(fd, 4) != 0) {
        (void)close(fd);
        listener->last_error = BH_MODBUS_POSIX_ERR_IO;
        return BH_MODBUS_ERR_TRANSPORT;
    }

    struct sockaddr_in bound;
    socklen_t bound_len = sizeof(bound);
    if (getsockname(fd, (struct sockaddr *)&bound, &bound_len) != 0) {
        (void)close(fd);
        listener->last_error = BH_MODBUS_POSIX_ERR_IO;
        return BH_MODBUS_ERR_TRANSPORT;
    }
    listener->fd = fd;
    listener->port = ntohs(bound.sin_port);
    listener->last_error = BH_MODBUS_POSIX_OK;
    if (out_port) {
        *out_port = listener->port;
    }
    return BH_MODBUS_OK;
}

int bh_modbus_posix_listener_accept(bh_modbus_posix_listener_t *listener,
                                    int *out_fd,
                                    uint64_t deadline_ns) {
    if (!listener || !out_fd || listener->fd < 0) {
        if (listener) {
            listener->last_error = BH_MODBUS_POSIX_ERR_INVALID_ARG;
        }
        return -1;
    }
    for (;;) {
        const int wr = posix_wait_fd(listener->fd, POLLIN, deadline_ns);
        if (wr == 0) {
            listener->last_error = BH_MODBUS_POSIX_ERR_TIMEOUT;
            return -1;
        }
        if (wr < 0) {
            listener->last_error = BH_MODBUS_POSIX_ERR_IO;
            return -1;
        }
        int fd;
        do {
            fd = accept(listener->fd, NULL, NULL);
        } while (fd < 0 && errno == EINTR);
        if (fd < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                continue;
            }
            listener->last_error = BH_MODBUS_POSIX_ERR_IO;
            return -1;
        }
        if (posix_set_nonblocking(fd) != 0) {
            (void)close(fd);
            listener->last_error = BH_MODBUS_POSIX_ERR_SOCKET;
            return -1;
        }
        *out_fd = fd;
        listener->last_error = BH_MODBUS_POSIX_OK;
        return 0;
    }
}

void bh_modbus_posix_listener_close(bh_modbus_posix_listener_t *listener) {
    if (!listener) {
        return;
    }
    if (listener->fd >= 0) {
        (void)close(listener->fd);
        listener->fd = -1;
    }
}
