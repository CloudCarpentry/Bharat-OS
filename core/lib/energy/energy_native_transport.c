#include "energy_native_transport.h"

#include <stddef.h>

#include "energy_link.h"

#define BH_ENERGY_SEND_TICKS 100U

static uint64_t transport_now_ns(void *ctx) {
    (void)ctx;
    uint64_t now = 0U;
    (void)bh_syscall(SYSCALL_TIME_GET, 1, (long)(uintptr_t)&now, 0, 0, 0, 0);
    return now;
}

static uint32_t remaining_ms(uint64_t now_ns, uint64_t deadline_ns) {
    if (now_ns >= deadline_ns) return 0U;
    uint64_t ns = deadline_ns - now_ns;
    uint64_t ms = (ns + 999999U) / 1000000U;
    if (ms == 0U) ms = 1U;
    if (ms > UINT32_MAX) ms = UINT32_MAX;
    return (uint32_t)ms;
}

static int transport_send(void *ctx, const uint8_t *buf, size_t len) {
    bh_energy_native_transport_t *self = ctx;
    if (!self || !buf || len == 0U || len > BH_ENERGY_IPC_DATA_MAX) return -1;
    bh_energy_ipc_msg_t message = {.kind = BH_ENERGY_IPC_MODBUS_ADU, .len = (uint32_t)len};
    for (size_t i = 0; i < len; ++i) message.data[i] = buf[i];
    if (ipc_endpoint_send(self->send_cap, &message, sizeof(message), BH_ENERGY_SEND_TICKS,
                          0U, 0U) != 0) {
        return -1;
    }
    self->sent++;
    return 0;
}

static int transport_recv(void *ctx, uint8_t *buf, size_t max_len, size_t *out_len,
                          uint64_t deadline_ns) {
    bh_energy_native_transport_t *self = ctx;
    if (!self || !buf || !out_len) return -1;
    *out_len = 0U;
    for (;;) {
        const uint64_t now = transport_now_ns(self);
        const uint32_t ms = remaining_ms(now, deadline_ns);
        if (ms == 0U) {
            self->timeouts++;
            return -1;
        }

        bh_energy_ipc_msg_t message;
        bh_ipc_receive_envelope_v1_t envelope = {0};
        uint32_t length = 0U;
        if (ipc_endpoint_receive_envelope(self->recv_cap, &message, sizeof(message), &length,
                                          ms, &envelope) != 0) {
            continue; /* timeout or interrupted: look at the deadline again */
        }
        if (envelope.authority_cap != 0U) (void)ipc_endpoint_close(envelope.authority_cap);
        if (envelope.reply_send_cap != 0U) (void)ipc_endpoint_close(envelope.reply_send_cap);

        if (length != sizeof(message) || message.kind != BH_ENERGY_IPC_MODBUS_ADU) {
            self->rejected_messages++;
            continue;
        }
        if (envelope.sender_pid != self->peer_pid) {
            self->rejected_senders++;
            continue;
        }
        if (message.len == 0U || message.len > BH_ENERGY_IPC_DATA_MAX || message.len > max_len) {
            self->rejected_messages++;
            return -1;
        }
        for (uint32_t i = 0; i < message.len; ++i) buf[i] = message.data[i];
        *out_len = message.len;
        self->received++;
        return 0;
    }
}

int bh_energy_native_transport_init(bh_energy_native_transport_t *self,
                                    uint32_t send_cap,
                                    uint32_t recv_cap,
                                    uint64_t peer_pid) {
    if (!self || send_cap == 0U || recv_cap == 0U || peer_pid == 0U) return -1;
    *self = (bh_energy_native_transport_t){0};
    self->send_cap = send_cap;
    self->recv_cap = recv_cap;
    self->peer_pid = peer_pid;
    self->transport.send = transport_send;
    self->transport.recv = transport_recv;
    self->transport.now_ns = transport_now_ns;
    self->transport.ctx = self;
    self->transport.send_deadline = NULL;
    self->transport.session_invalidate = NULL;
    return 0;
}

int bh_energy_native_transport_set_fault(bh_energy_native_transport_t *self, uint8_t fault) {
    if (!self || fault > BH_ENERGY_FAULT_DISCONNECTED) return -1;
    bh_energy_ipc_msg_t message = {.kind = BH_ENERGY_IPC_CONTROL, .len = 1U};
    message.data[0] = fault;
    if (ipc_endpoint_send(self->send_cap, &message, sizeof(message), BH_ENERGY_SEND_TICKS,
                          0U, 0U) != 0) {
        self->control_errors++;
        return -1;
    }
    self->control_sent++;
    return 0;
}
