#include <stdbool.h>
#include <stdint.h>

#include "bharat/stacks/modbus/modbus.h"
#include "energy_link.h"
#include "ipc_user.h"
#include "machine_link.h"

/* A read-only industrial meter. It is simulated hardware: it uses the portable
 * meter register map and the portable Modbus codec, and exchanges encoded RTU
 * frames with the energy logger over native IPC. Nothing here is an RS-485
 * transceiver and no measurement is handed to the logger directly. */

static bh_modbus_meter_sim_t g_meter;
static uint8_t g_fault;
static uint32_t g_send_cap;
static uint64_t g_peer;
static uint32_t g_scenario_step;

static void send_reply(const uint8_t *adu, size_t len) {
    if (g_send_cap == 0U || len == 0U || len > BH_ENERGY_IPC_DATA_MAX) return;
    bh_energy_ipc_msg_t message = {.kind = BH_ENERGY_IPC_MODBUS_ADU, .len = (uint32_t)len};
    for (size_t i = 0; i < len; ++i) message.data[i] = adu[i];
    (void)ipc_endpoint_send(g_send_cap, &message, sizeof(message), 100U, 0U, 0U);
}

static void answer_request(const uint8_t *request, size_t len) {
    uint8_t unit_id = 0U;
    bh_modbus_pdu_t req = {0};
    bh_modbus_pdu_t resp = {0};
    if (bh_modbus_rtu_decode(request, len, &unit_id, &req) != BH_MODBUS_OK) return;
    uint16_t scenario_voltage = g_meter.input_regs[BH_MODBUS_METER_REG_VOLTAGE_DV];
    if (g_fault == BH_ENERGY_FAULT_NONE) {
        scenario_voltage = 2310U;
    } else if (g_fault == BH_ENERGY_FAULT_HIGH_VOLTAGE) {
        scenario_voltage = 2600U;
    } else if (g_fault == BH_ENERGY_FAULT_LOW_VOLTAGE) {
        scenario_voltage = 2100U;
    } else if (g_fault == BH_ENERGY_FAULT_VOLTAGE_DRIFT) {
        scenario_voltage = scenario_voltage + 5U;
        if (scenario_voltage > 2500U) scenario_voltage = 2500U;
    } else if (g_fault == BH_ENERGY_FAULT_SUDDEN_CHANGE) {
        scenario_voltage = 2700U;
    } else if (g_fault == BH_ENERGY_FAULT_VOLTAGE_OSCILLATION) {
        scenario_voltage = (g_scenario_step & 1U) != 0U ? 2410U : 2390U;
    } else if (g_fault == BH_ENERGY_FAULT_VOLTAGE_STUCK) {
        scenario_voltage = 2305U;
    }
    g_scenario_step++;
    g_meter.input_regs[BH_MODBUS_METER_REG_VOLTAGE_DV] = scenario_voltage;
    (void)bh_modbus_server_handle_pdu(&g_meter.map, &req, &resp);

    uint8_t reply[BH_MODBUS_RTU_MAX_ADU];
    size_t reply_len = 0U;
    if (bh_modbus_rtu_encode(unit_id, &resp, reply, sizeof(reply), &reply_len) != BH_MODBUS_OK) {
        return;
    }
    if (g_fault == BH_ENERGY_FAULT_BAD_CRC && reply_len >= 2U) {
        reply[reply_len - 1U] ^= 0xFFU; /* a frame that the receiver must reject */
    } else if (g_fault == BH_ENERGY_FAULT_WRONG_UNIT && reply_len >= 3U) {
        /* Valid CRC, wrong unit id. */
        reply[0] ^= 0xFFU;
        if (reply[0] == unit_id) reply[0] ^= 0x01U;
        /* recompute CRC */
        uint16_t crc = bh_modbus_crc16(reply, reply_len - 2U);
        reply[reply_len - 2U] = (uint8_t)(crc & 0xFFU);
        reply[reply_len - 1U] = (uint8_t)((crc >> 8) & 0xFFU);
    } else if (g_fault == BH_ENERGY_FAULT_MALFORMED_PAYLOAD && reply_len >= 4U) {
        /* Valid CRC, but byte count does not match the payload. */
        reply[2] = 1U;
        uint16_t crc = bh_modbus_crc16(reply, reply_len - 2U);
        reply[reply_len - 2U] = (uint8_t)(crc & 0xFFU);
        reply[reply_len - 1U] = (uint8_t)((crc >> 8) & 0xFFU);
    } else if (g_fault == BH_ENERGY_FAULT_INVALID_MEASUREMENT && reply_len >= 6U) {
        /* Valid CRC, but voltage register out of range. */
        /* voltage register is first data register: offset 3..4 */
        reply[3] = 0x17U; /* 6001 >> 8 */
        reply[4] = 0x71U; /* 6001 & 0xFF */
        uint16_t crc = bh_modbus_crc16(reply, reply_len - 2U);
        reply[reply_len - 2U] = (uint8_t)(crc & 0xFFU);
        reply[reply_len - 1U] = (uint8_t)((crc >> 8) & 0xFFU);
    }
    send_reply(reply, reply_len);
}

void _start(const bharat_user_startup_t *startup) {
    bh_machine_program_t self = bh_machine_begin(startup);
    uint32_t recv_cap = 0U;
    if (!bh_energy_await_config(&self, &g_send_cap, &recv_cap, &g_peer)) {
        bh_machine_stop(&self, 1);
    }

    bh_modbus_meter_sim_init_ex(&g_meter, 2310u, 5000u, 4998u, 285, 98u);
    bh_machine_report(&self, BH_BOOTSTRAP_EVENT_READY, 0);

    for (;;) {
        bh_energy_ipc_msg_t message;
        bh_ipc_receive_envelope_v1_t envelope = {0};
        uint32_t length = 0U;
        if (ipc_endpoint_receive_envelope(recv_cap, &message, sizeof(message), &length, 1000U,
                                          &envelope) != 0) {
            bh_machine_alive(&self, bh_machine_now());
            continue;
        }
        if (envelope.authority_cap != 0U) (void)ipc_endpoint_close(envelope.authority_cap);
        if (envelope.reply_send_cap != 0U) (void)ipc_endpoint_close(envelope.reply_send_cap);
        if (envelope.sender_pid != g_peer || length != sizeof(message)) continue;

        if (message.kind == BH_ENERGY_IPC_CONTROL) {
            if (message.len == 1U && message.data[0] <= BH_ENERGY_FAULT_DISCONNECTED) {
                g_fault = message.data[0];
            }
        } else if (message.kind == BH_ENERGY_IPC_MODBUS_ADU) {
            if (message.len > BH_ENERGY_IPC_DATA_MAX) continue;
            if (g_fault != BH_ENERGY_FAULT_DISCONNECTED) {
                if (g_fault == BH_ENERGY_FAULT_DROP_REPLY) {
                    g_fault = BH_ENERGY_FAULT_NONE; /* one reply is lost */
                } else {
                    answer_request(message.data, message.len);
                }
            }
        }
        bh_machine_alive(&self, bh_machine_now());
    }
}
