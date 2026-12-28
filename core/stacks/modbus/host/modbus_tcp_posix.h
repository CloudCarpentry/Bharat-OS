#ifndef BHARAT_STACKS_MODBUS_TCP_POSIX_H
#define BHARAT_STACKS_MODBUS_TCP_POSIX_H

/* Host-only POSIX TCP transport adapter for the freestanding Modbus library.
 * This header and source are NOT part of bharatos_stack_modbus and are not
 * used by the freestanding library. All endpoints are loopback-only unless
 * allow_non_loopback is explicitly set. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/socket.h>

#include "bharat/stacks/modbus/modbus.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BH_MODBUS_POSIX_OK = 0,
    BH_MODBUS_POSIX_ERR_INVALID_ARG,
    BH_MODBUS_POSIX_ERR_LOOPBACK_REQUIRED,
    BH_MODBUS_POSIX_ERR_RESOLVE,
    BH_MODBUS_POSIX_ERR_SOCKET,
    BH_MODBUS_POSIX_ERR_CONNECT_TIMEOUT,
    BH_MODBUS_POSIX_ERR_CONNECT_REFUSED,
    BH_MODBUS_POSIX_ERR_CONNECT_FAILED,
    BH_MODBUS_POSIX_ERR_TIMEOUT,
    BH_MODBUS_POSIX_ERR_EOF,
    BH_MODBUS_POSIX_ERR_DISCONNECTED,
    BH_MODBUS_POSIX_ERR_RECONNECT_EXHAUSTED,
    BH_MODBUS_POSIX_ERR_IO,
    BH_MODBUS_POSIX_ERR_DEADLINE
} bh_modbus_posix_error_t;

typedef struct {
    const char *host;               /* NULL -> "127.0.0.1"; numeric or localhost */
    uint16_t port;                  /* remote TCP port, must be non-zero */
    uint64_t connect_timeout_ns;    /* per connect attempt; 0 -> 500 ms */
    uint64_t default_io_timeout_ns; /* legacy send callback bound; 0 -> 1 s */
    uint32_t max_connect_attempts;  /* initial connect retries; 0 -> 1 */
    uint32_t max_reconnect_attempts;/* retries after disconnect/invalidate */
    uint64_t retry_delay_ns;        /* delay between connect attempts */
    bool allow_non_loopback;        /* false: reject non-loopback addresses */
    int send_buffer_bytes;          /* >0: setsockopt(SO_SNDBUF) on sockets */
} bh_modbus_posix_config_t;

typedef struct {
    int fd;
    struct sockaddr_storage addr;
    socklen_t addr_len;
    bh_modbus_posix_config_t config;
    bh_modbus_posix_error_t last_error;
    bool connected;
    bool ever_connected;
    bool eof;
    uint64_t connect_attempts;
    uint64_t reconnect_attempts;
    uint64_t connections;
    uint64_t disconnects;
    uint64_t bytes_sent;
    uint64_t bytes_received;
} bh_modbus_posix_t;

/* Initialise adapter state and resolve the remote address. Does not connect. */
bh_modbus_status_t bh_modbus_posix_init(bh_modbus_posix_t *ctx,
                                        const bh_modbus_posix_config_t *config);

/* Populate a bh_modbus_transport_t with send, recv, now_ns, ctx,
 * send_deadline and session_invalidate callbacks. */
void bh_modbus_posix_fill_transport(bh_modbus_posix_t *ctx,
                                    bh_modbus_transport_t *out_transport);

/* Close the socket and discard connection state. The next send/recv reconnects
 * with bounded reconnect attempts. Safe to call repeatedly. */
void bh_modbus_posix_invalidate(bh_modbus_posix_t *ctx);

/* Close the socket and release resources. Counters remain readable. */
void bh_modbus_posix_close(bh_modbus_posix_t *ctx);

bh_modbus_posix_error_t bh_modbus_posix_last_error(const bh_modbus_posix_t *ctx);
const char *bh_modbus_posix_error_name(bh_modbus_posix_error_t error);
bool bh_modbus_posix_is_connected(const bh_modbus_posix_t *ctx);
bool bh_modbus_posix_eof(const bh_modbus_posix_t *ctx);
int bh_modbus_posix_fd(const bh_modbus_posix_t *ctx);

/* Monotonic nanoseconds, shared by transport and host test/demo helpers. */
uint64_t bh_modbus_posix_now_ns(void);

/* Loopback-only TCP listener helper (binds 127.0.0.1, non-blocking). */
typedef struct {
    int fd;
    uint16_t port;
    bh_modbus_posix_error_t last_error;
} bh_modbus_posix_listener_t;

/* port=0 selects an ephemeral port; actual port is written to out_port. */
bh_modbus_status_t bh_modbus_posix_listener_init(bh_modbus_posix_listener_t *listener,
                                                 uint16_t port,
                                                 uint16_t *out_port);
/* Accept one connection before deadline_ns. Returns 0 with a non-blocking fd,
 * or -1 on timeout/error (listener->last_error distinguishes the cause). */
int bh_modbus_posix_listener_accept(bh_modbus_posix_listener_t *listener,
                                    int *out_fd,
                                    uint64_t deadline_ns);
void bh_modbus_posix_listener_close(bh_modbus_posix_listener_t *listener);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_STACKS_MODBUS_TCP_POSIX_H */
