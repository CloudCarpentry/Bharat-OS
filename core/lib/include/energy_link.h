#ifndef BHARAT_ENERGY_LINK_H
#define BHARAT_ENERGY_LINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <bharat/uapi/bootstrap/service_launch.h>
#include <bharat/uapi/init/bootstrap.h>
#include <bharat/uapi/ipc/envelope.h>
#include <ipc_user.h>
#include <machine_link.h>

/*
 * How rt-supervisor connects the native energy monitor and its simulated meter.
 *
 * The two programs run in separate processes. rt-supervisor creates two IPC
 * endpoints and sends one half of each to each program:
 *
 *   energy_logger       sends Modbus RTU ADUs to the meter simulator
 *   energy_meter_simulator  decodes them, reads its read-only register map,
 *                           and sends the encoded Modbus response back
 *
 * Only the encoded Modbus bytes cross this link. No precomputed measurement is
 * passed to bh_energy_monitor_poll(). The link is simulated hardware: it is not
 * RS-485 and does not test electrical behaviour.
 */

#define BH_ENERGY_LINK_VERSION 1U

#define BH_ENERGY_ID_METER_SIMULATOR 25U
#define BH_ENERGY_ID_LOGGER          26U

#define BH_ENERGY_METER_MODULE "services/energy_meter_simulator"
#define BH_ENERGY_LOGGER_MODULE "services/energy_logger"

typedef enum {
    BH_ENERGY_LINK_SEND_CAP = 1U, /* with a send capability */
    BH_ENERGY_LINK_RECV_CAP = 2U, /* with a receive capability */
    BH_ENERGY_LINK_PEER     = 3U, /* value: the process id of the other program */
} bh_energy_link_kind_t;

typedef struct {
    uint32_t version;
    uint32_t kind;
    uint64_t value;
} bh_energy_link_t;

_Static_assert(sizeof(bh_energy_link_t) == 16U, "energy link wire size");
_Static_assert(offsetof(bh_energy_link_t, value) == 8U, "energy link value offset");

/* One IPC message holds one encoded Modbus RTU ADU, or one control command.
 * The bound is the RTOS endpoint payload ceiling (64 bytes). A full 10-register
 * meter response is 25 bytes. */
#define BH_ENERGY_IPC_DATA_MAX 56U

typedef enum {
    BH_ENERGY_IPC_MODBUS_ADU = 1U,
    BH_ENERGY_IPC_CONTROL    = 2U,
} bh_energy_ipc_kind_t;

typedef enum {
    BH_ENERGY_FAULT_NONE               = 0U,
    BH_ENERGY_FAULT_BAD_CRC            = 1U,
    BH_ENERGY_FAULT_DROP_REPLY         = 2U,
    BH_ENERGY_FAULT_WRONG_UNIT         = 3U,
    BH_ENERGY_FAULT_MALFORMED_PAYLOAD  = 4U,
    BH_ENERGY_FAULT_INVALID_MEASUREMENT = 5U,
    BH_ENERGY_FAULT_HIGH_VOLTAGE         = 6U,
    BH_ENERGY_FAULT_LOW_VOLTAGE          = 7U,
    BH_ENERGY_FAULT_VOLTAGE_DRIFT        = 8U,
    BH_ENERGY_FAULT_SUDDEN_CHANGE        = 9U,
    BH_ENERGY_FAULT_VOLTAGE_OSCILLATION  = 10U,
    BH_ENERGY_FAULT_VOLTAGE_STUCK        = 11U,
    BH_ENERGY_FAULT_DISCONNECTED         = 12U,
} bh_energy_fault_t;

typedef struct {
    uint32_t kind;
    uint32_t len;
    uint8_t data[BH_ENERGY_IPC_DATA_MAX];
} bh_energy_ipc_msg_t;

_Static_assert(sizeof(bh_energy_ipc_msg_t) == 64U, "energy IPC message size");

/* Receives one message and the kernel-authenticated envelope around it.
 * *out_cap is a transferred capability that the caller owns, or 0.
 * Returns 0 on timeout. */
static inline uint32_t bh_energy_receive(bh_machine_program_t *self,
                                         uint64_t ticks,
                                         bh_energy_link_t *out,
                                         uint64_t *out_sender,
                                         uint32_t *out_cap) {
    bh_ipc_receive_envelope_v1_t envelope = {0};
    uint32_t length = 0;
    *out_cap = 0;
    *out_sender = 0;
    if (ipc_endpoint_receive_envelope(self->receive_cap, out, sizeof(*out), &length, ticks,
                                      &envelope) != 0) {
        return 0;
    }
    *out_cap = envelope.authority_cap != 0U ? envelope.authority_cap : envelope.reply_send_cap;
    *out_sender = envelope.sender_pid;
    if (self->supervisor == 0U) self->supervisor = envelope.sender_pid;
    return length;
}

/* Waits for the two endpoint halves and the peer process id from the supervisor.
 * Anything that does not come from the supervisor is closed and ignored. */
static inline bool bh_energy_await_config(bh_machine_program_t *self,
                                          uint32_t *send_cap,
                                          uint32_t *recv_cap,
                                          uint64_t *peer) {
    *send_cap = 0U;
    *recv_cap = 0U;
    *peer = 0U;
    for (;;) {
        bh_energy_link_t message = {0};
        uint64_t sender = 0;
        uint32_t cap = 0;
        const uint32_t length = bh_energy_receive(self, 1000U, &message, &sender, &cap);
        if (length == 0U) continue;
        const bool from_supervisor = sender != 0U && sender == self->supervisor;
        if (!from_supervisor || length != sizeof(message) ||
            message.version != BH_ENERGY_LINK_VERSION) {
            if (cap != 0U) (void)ipc_endpoint_close(cap);
            continue;
        }
        if (message.kind == BH_ENERGY_LINK_SEND_CAP && *send_cap == 0U && cap != 0U) {
            *send_cap = cap;
            cap = 0U;
        } else if (message.kind == BH_ENERGY_LINK_RECV_CAP && *recv_cap == 0U && cap != 0U) {
            *recv_cap = cap;
            cap = 0U;
        } else if (message.kind == BH_ENERGY_LINK_PEER && *peer == 0U) {
            *peer = message.value;
        }
        if (cap != 0U) (void)ipc_endpoint_close(cap);
        if (*send_cap != 0U && *recv_cap != 0U && *peer != 0U) return true;
    }
}

#endif /* BHARAT_ENERGY_LINK_H */
