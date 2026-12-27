#include "bharat/stacks/modbus/modbus.h"

static bool range_valid(uint16_t start, uint16_t qty, uint16_t count) {
    return qty > 0u && start < count && qty <= (uint16_t)(count - start);
}

void bh_modbus_encode_exception(uint8_t fc, uint8_t ex_code, bh_modbus_pdu_t *out_resp) {
    if (!out_resp) {
        return;
    }
    out_resp->fc = (uint8_t)(fc | BH_MODBUS_FC_EXCEPTION_BIT);
    out_resp->data[0] = ex_code;
    out_resp->data_len = 1u;
}

static bh_modbus_status_t handle_read_bits(const uint8_t *bits,
                                           uint16_t bit_count,
                                           const bh_modbus_pdu_t *req,
                                           bh_modbus_pdu_t *resp) {
    if (req->data_len != 4u) {
        bh_modbus_encode_exception(req->fc, BH_MODBUS_EX_ILLEGAL_DATA_VALUE, resp);
        return BH_MODBUS_ERR_BAD_LENGTH;
    }
    const uint16_t addr = bh_modbus_get_be16(req->data + 0u);
    const uint16_t qty = bh_modbus_get_be16(req->data + 2u);
    if (qty < 1u || qty > BH_MODBUS_MAX_COILS_READ) {
        bh_modbus_encode_exception(req->fc, BH_MODBUS_EX_ILLEGAL_DATA_VALUE, resp);
        return BH_MODBUS_ERR_EXCEPTION;
    }
    if (!bits || !range_valid(addr, qty, bit_count)) {
        bh_modbus_encode_exception(req->fc, BH_MODBUS_EX_ILLEGAL_DATA_ADDRESS, resp);
        return BH_MODBUS_ERR_EXCEPTION;
    }

    const size_t byte_count = ((size_t)qty + 7u) / 8u;
    if (1u + byte_count > BH_MODBUS_MAX_PDU_DATA) {
        bh_modbus_encode_exception(req->fc, BH_MODBUS_EX_ILLEGAL_DATA_VALUE, resp);
        return BH_MODBUS_ERR_BAD_LENGTH;
    }

    resp->fc = req->fc;
    resp->data[0] = (uint8_t)byte_count;
    for (size_t i = 0; i < byte_count; i++) {
        resp->data[1u + i] = 0u;
    }
    for (uint16_t i = 0; i < qty; i++) {
        const uint16_t bit_idx = (uint16_t)(addr + i);
        const uint8_t src_byte = bits[bit_idx / 8u];
        if ((src_byte & (uint8_t)(1u << (bit_idx % 8u))) != 0u) {
            resp->data[1u + (i / 8u)] |= (uint8_t)(1u << (i % 8u));
        }
    }
    resp->data_len = 1u + byte_count;
    return BH_MODBUS_OK;
}

static bh_modbus_status_t handle_read_regs(const uint16_t *regs,
                                           uint16_t reg_count,
                                           const bh_modbus_pdu_t *req,
                                           bh_modbus_pdu_t *resp) {
    if (req->data_len != 4u) {
        bh_modbus_encode_exception(req->fc, BH_MODBUS_EX_ILLEGAL_DATA_VALUE, resp);
        return BH_MODBUS_ERR_BAD_LENGTH;
    }
    const uint16_t addr = bh_modbus_get_be16(req->data + 0u);
    const uint16_t qty = bh_modbus_get_be16(req->data + 2u);
    if (qty < 1u || qty > BH_MODBUS_MAX_REGS_READ) {
        bh_modbus_encode_exception(req->fc, BH_MODBUS_EX_ILLEGAL_DATA_VALUE, resp);
        return BH_MODBUS_ERR_EXCEPTION;
    }
    if (!regs || !range_valid(addr, qty, reg_count)) {
        bh_modbus_encode_exception(req->fc, BH_MODBUS_EX_ILLEGAL_DATA_ADDRESS, resp);
        return BH_MODBUS_ERR_EXCEPTION;
    }

    const size_t byte_count = (size_t)qty * 2u;
    if (1u + byte_count > BH_MODBUS_MAX_PDU_DATA) {
        bh_modbus_encode_exception(req->fc, BH_MODBUS_EX_ILLEGAL_DATA_VALUE, resp);
        return BH_MODBUS_ERR_BAD_LENGTH;
    }

    resp->fc = req->fc;
    resp->data[0] = (uint8_t)byte_count;
    for (uint16_t i = 0; i < qty; i++) {
        bh_modbus_put_be16(resp->data + 1u + ((size_t)i * 2u), regs[addr + i]);
    }
    resp->data_len = 1u + byte_count;
    return BH_MODBUS_OK;
}

static bh_modbus_status_t handle_write_single_reg(bh_modbus_reg_map_t *map,
                                                  const bh_modbus_pdu_t *req,
                                                  bh_modbus_pdu_t *resp) {
    if (map->read_only) {
        bh_modbus_encode_exception(req->fc, BH_MODBUS_EX_ILLEGAL_FUNCTION, resp);
        return BH_MODBUS_ERR_READ_ONLY;
    }
    if (req->data_len != 4u) {
        bh_modbus_encode_exception(req->fc, BH_MODBUS_EX_ILLEGAL_DATA_VALUE, resp);
        return BH_MODBUS_ERR_BAD_LENGTH;
    }
    const uint16_t addr = bh_modbus_get_be16(req->data + 0u);
    const uint16_t val = bh_modbus_get_be16(req->data + 2u);
    if (!map->holding_regs || addr >= map->holding_count) {
        bh_modbus_encode_exception(req->fc, BH_MODBUS_EX_ILLEGAL_DATA_ADDRESS, resp);
        return BH_MODBUS_ERR_EXCEPTION;
    }
    map->holding_regs[addr] = val;
    resp->fc = req->fc;
    resp->data_len = 4u;
    for (size_t i = 0; i < 4u; i++) {
        resp->data[i] = req->data[i];
    }
    return BH_MODBUS_OK;
}

bh_modbus_status_t bh_modbus_server_handle_pdu(bh_modbus_reg_map_t *map,
                                               const bh_modbus_pdu_t *req,
                                               bh_modbus_pdu_t *resp) {
    if (!map || !req || !resp) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    switch (req->fc) {
        case BH_MODBUS_FC_READ_COILS:
            return handle_read_bits(map->coils, map->coil_count, req, resp);
        case BH_MODBUS_FC_READ_DISCRETE_INPUTS:
            return handle_read_bits(map->discrete_inputs, map->discrete_count, req, resp);
        case BH_MODBUS_FC_READ_HOLDING_REGS:
            return handle_read_regs(map->holding_regs, map->holding_count, req, resp);
        case BH_MODBUS_FC_READ_INPUT_REGS:
            return handle_read_regs(map->input_regs, map->input_count, req, resp);
        case BH_MODBUS_FC_WRITE_SINGLE_REG:
            return handle_write_single_reg(map, req, resp);
        case BH_MODBUS_FC_WRITE_SINGLE_COIL:
        case BH_MODBUS_FC_WRITE_MULTIPLE_COILS:
        case BH_MODBUS_FC_WRITE_MULTIPLE_REGS:
            if (map->read_only) {
                bh_modbus_encode_exception(req->fc, BH_MODBUS_EX_ILLEGAL_FUNCTION, resp);
                return BH_MODBUS_ERR_READ_ONLY;
            }
            bh_modbus_encode_exception(req->fc, BH_MODBUS_EX_ILLEGAL_FUNCTION, resp);
            return BH_MODBUS_ERR_EXCEPTION;
        default:
            bh_modbus_encode_exception(req->fc, BH_MODBUS_EX_ILLEGAL_FUNCTION, resp);
            return BH_MODBUS_ERR_EXCEPTION;
    }
}

void bh_modbus_meter_sim_init(bh_modbus_meter_sim_t *sim,
                              uint16_t voltage_dv,
                              uint16_t current_ma,
                              uint16_t freq_chz,
                              int16_t temp_dc) {
    if (!sim) {
        return;
    }
    const uint32_t power_mw = (uint32_t)voltage_dv * (uint32_t)current_ma / 10u;
    sim->input_regs[0] = voltage_dv;
    sim->input_regs[1] = current_ma;
    sim->input_regs[2] = (uint16_t)(power_mw / 1000u);
    sim->input_regs[3] = 98u; /* 0.98 power factor in centi-units */
    sim->input_regs[4] = freq_chz;
    sim->input_regs[5] = (uint16_t)temp_dc;
    sim->input_regs[6] = 0x0001u; /* OK status bit */
    sim->input_regs[7] = 1234u;   /* simulated cumulative kWh */

    sim->holding_regs[0] = 2300u; /* 230.0 V rated */
    sim->holding_regs[1] = 16000u;/* 16.0 A rated */
    sim->holding_regs[2] = 1000u; /* 1000 ms poll interval */
    sim->holding_regs[3] = 1u;    /* read-only demonstration mode */

    sim->discrete[0] = 0x01u;     /* mains_ok = 1 */
    sim->coils[0] = 0x00u;

    sim->map.coils = sim->coils;
    sim->map.coil_count = 8u;
    sim->map.discrete_inputs = sim->discrete;
    sim->map.discrete_count = 8u;
    sim->map.holding_regs = sim->holding_regs;
    sim->map.holding_count = 4u;
    sim->map.input_regs = sim->input_regs;
    sim->map.input_count = 8u;
    sim->map.read_only = true;
}
