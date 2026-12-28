#ifndef BHARAT_ENERGY_NATIVE_TRANSPORT_H
#define BHARAT_ENERGY_NATIVE_TRANSPORT_H

#include <stdint.h>

#include "bharat/stacks/modbus/modbus.h"

/*
 * Native Bharat-OS transport for the portable Modbus library.
 *
 * It uses only the existing IPC endpoint interface and monotonic kernel time.
 * One IPC message carries one encoded Modbus RTU ADU. It is simulated hardware:
 * separate native processes exchange real encoded frames, and no POSIX serial,
 * socket, poll or PTY code is used. It does not model RS-485 timing or
 * direction control.
 */
typedef struct {
    bh_modbus_transport_t transport; /* the portable contract */
    uint32_t send_cap;               /* to the meter simulator's receive endpoint */
    uint32_t recv_cap;               /* this program's receive endpoint */
    uint64_t peer_pid;               /* the meter simulator's process id */
    uint64_t sent;
    uint64_t received;
    uint64_t timeouts;
    uint64_t rejected_senders;
    uint64_t rejected_messages;
    uint64_t control_sent;
    uint64_t control_errors;
} bh_energy_native_transport_t;

/* Returns 0 on success. The capability handles stay owned by the caller. */
int bh_energy_native_transport_init(bh_energy_native_transport_t *self,
                                    uint32_t send_cap,
                                    uint32_t recv_cap,
                                    uint64_t peer_pid);

/* Asks the meter simulator to corrupt or drop its next reply.
 * The control message is received before the following Modbus request because
 * the endpoint has one message slot: the request send waits until the
 * simulator has taken the control message. */
int bh_energy_native_transport_set_fault(bh_energy_native_transport_t *self,
                                         uint8_t fault);

#endif /* BHARAT_ENERGY_NATIVE_TRANSPORT_H */
