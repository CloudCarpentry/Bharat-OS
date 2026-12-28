#ifndef BHARAT_STACKS_MODBUS_SERIAL_POSIX_H
#define BHARAT_STACKS_MODBUS_SERIAL_POSIX_H

/* Host-only POSIX serial transport adapter for the freestanding Modbus RTU
 * library. This header and source are NOT part of bharatos_stack_modbus and
 * are not used by the freestanding library.
 *
 * Pseudo-terminal (PTY) testing exercises real byte-stream framing, partial
 * reads/writes and timeout/recovery behaviour. It does NOT validate physical
 * RS-485 electrical behaviour (A/B levels, biasing, termination, common-mode
 * range, isolation) or half-duplex hardware direction control (RTS/DE). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bharat/stacks/modbus/modbus.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BH_MODBUS_SERIAL_PATH_MAX 256u

typedef enum {
    BH_MODBUS_SERIAL_OK = 0,
    BH_MODBUS_SERIAL_ERR_INVALID_ARG,
    BH_MODBUS_SERIAL_ERR_OPEN,
    BH_MODBUS_SERIAL_ERR_TERMIOS,
    BH_MODBUS_SERIAL_ERR_BAUD_UNSUPPORTED,
    BH_MODBUS_SERIAL_ERR_TIMEOUT,
    BH_MODBUS_SERIAL_ERR_EOF,
    BH_MODBUS_SERIAL_ERR_DISCONNECTED,
    BH_MODBUS_SERIAL_ERR_REOPEN_EXHAUSTED,
    BH_MODBUS_SERIAL_ERR_IO,
    BH_MODBUS_SERIAL_ERR_DEADLINE
} bh_modbus_serial_error_t;

typedef struct {
    const char *device_path;        /* tty device or PTY slave path, required */
    bh_modbus_rtu_config_t rtu;     /* baud, parity, stop bits (1 or 2) */
    uint64_t default_io_timeout_ns; /* legacy send callback bound; 0 -> 1 s */
    uint32_t max_open_attempts;     /* initial + reopen attempts; 0 -> 1 */
    uint64_t reopen_delay_ns;       /* delay between open attempts */
} bh_modbus_serial_config_t;

typedef struct {
    int fd;
    char device_path[BH_MODBUS_SERIAL_PATH_MAX];
    bh_modbus_serial_config_t config;
    bh_modbus_serial_error_t last_error;
    bool is_open;
    bool ever_opened;
    bool eof;
    uint64_t open_attempts;
    uint64_t reopen_attempts;
    uint64_t opens;
    uint64_t disconnects;
    uint64_t bytes_sent;
    uint64_t bytes_received;
    uint64_t send_timeouts;
    uint64_t receive_timeouts;
} bh_modbus_serial_posix_t;

/* Initialise adapter state and validate the RTU configuration. Does not open
 * the device. */
bh_modbus_status_t bh_modbus_serial_posix_init(bh_modbus_serial_posix_t *ctx,
                                               const bh_modbus_serial_config_t *config);

/* Populate a bh_modbus_transport_t with send, recv, now_ns, ctx,
 * send_deadline and session_invalidate callbacks. */
void bh_modbus_serial_posix_fill_transport(bh_modbus_serial_posix_t *ctx,
                                           bh_modbus_transport_t *out_transport);

/* Close the device and discard state. The next send/recv reopens with bounded
 * attempts. Safe to call repeatedly. */
void bh_modbus_serial_posix_invalidate(bh_modbus_serial_posix_t *ctx);

/* Close the device and release resources. Counters remain readable. */
void bh_modbus_serial_posix_close(bh_modbus_serial_posix_t *ctx);

bh_modbus_serial_error_t bh_modbus_serial_posix_last_error(const bh_modbus_serial_posix_t *ctx);
const char *bh_modbus_serial_posix_error_name(bh_modbus_serial_error_t error);
bool bh_modbus_serial_posix_is_open(const bh_modbus_serial_posix_t *ctx);
bool bh_modbus_serial_posix_eof(const bh_modbus_serial_posix_t *ctx);
int bh_modbus_serial_posix_fd(const bh_modbus_serial_posix_t *ctx);

uint64_t bh_modbus_serial_posix_now_ns(void);

/* Create a PTY pair for host tests/demos: returns the master fd (caller owns
 * it) and writes the slave device path into slave_path. */
bh_modbus_status_t bh_modbus_serial_posix_open_pty(char *slave_path,
                                                   size_t slave_path_cap,
                                                   int *out_master_fd);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_STACKS_MODBUS_SERIAL_POSIX_H */
