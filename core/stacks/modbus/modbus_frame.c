#include "bharat/stacks/modbus/modbus.h"

static void copy_bytes(uint8_t *dst, const uint8_t *src, size_t n) {
    for (size_t i = 0; i < n; i++) {
        dst[i] = src[i];
    }
}

bh_modbus_status_t bh_modbus_rtu_encode(uint8_t unit_id,
                                        const bh_modbus_pdu_t *pdu,
                                        uint8_t *out_buf,
                                        size_t out_cap,
                                        size_t *out_len) {
    if (!pdu || !out_buf || !out_len) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    if (pdu->data_len > BH_MODBUS_MAX_PDU_DATA) {
        return BH_MODBUS_ERR_BAD_LENGTH;
    }
    const size_t body_len = 2u + pdu->data_len; /* unit + fc + data */
    const size_t total = body_len + 2u;          /* + CRC-16 */
    if (total > BH_MODBUS_RTU_MAX_ADU) {
        return BH_MODBUS_ERR_BAD_LENGTH;
    }
    if (out_cap < total) {
        return BH_MODBUS_ERR_BUFFER_TOO_SMALL;
    }

    out_buf[0] = unit_id;
    out_buf[1] = pdu->fc;
    if (pdu->data_len > 0u) {
        copy_bytes(out_buf + 2u, pdu->data, pdu->data_len);
    }
    const uint16_t crc = bh_modbus_crc16(out_buf, body_len);
    /* Modbus RTU transmits CRC-16 LSB first (little-endian). */
    bh_modbus_put_le16(out_buf + body_len, crc);
    *out_len = total;
    return BH_MODBUS_OK;
}

bh_modbus_status_t bh_modbus_rtu_decode(const uint8_t *buf,
                                        size_t len,
                                        uint8_t *out_unit_id,
                                        bh_modbus_pdu_t *out_pdu) {
    if (!buf || !out_unit_id || !out_pdu) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    if (len < BH_MODBUS_RTU_MIN_ADU || len > BH_MODBUS_RTU_MAX_ADU) {
        return BH_MODBUS_ERR_BAD_LENGTH;
    }

    const size_t body_len = len - 2u;
    const uint16_t expected_crc = bh_modbus_crc16(buf, body_len);
    const uint16_t got_crc = bh_modbus_get_le16(buf + body_len);
    if (got_crc != expected_crc) {
        return BH_MODBUS_ERR_BAD_CRC;
    }

    const size_t data_len = body_len - 2u;
    if (data_len > BH_MODBUS_MAX_PDU_DATA) {
        return BH_MODBUS_ERR_BAD_LENGTH;
    }

    *out_unit_id = buf[0];
    out_pdu->fc = buf[1];
    out_pdu->data_len = data_len;
    if (data_len > 0u) {
        copy_bytes(out_pdu->data, buf + 2u, data_len);
    }
    return BH_MODBUS_OK;
}

bh_modbus_status_t bh_modbus_tcp_encode(uint16_t transaction_id,
                                        uint8_t unit_id,
                                        const bh_modbus_pdu_t *pdu,
                                        uint8_t *out_buf,
                                        size_t out_cap,
                                        size_t *out_len) {
    if (!pdu || !out_buf || !out_len) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    if (pdu->data_len > BH_MODBUS_MAX_PDU_DATA) {
        return BH_MODBUS_ERR_BAD_LENGTH;
    }
    const size_t pdu_len = 1u + pdu->data_len;
    const size_t mbap_length = 1u + pdu_len; /* unit_id + pdu */
    const size_t total = BH_MODBUS_MBAP_LEN + pdu_len;
    if (total > BH_MODBUS_TCP_MAX_ADU || mbap_length > 0xFFFFu) {
        return BH_MODBUS_ERR_BAD_LENGTH;
    }
    if (out_cap < total) {
        return BH_MODBUS_ERR_BUFFER_TOO_SMALL;
    }

    bh_modbus_put_be16(out_buf + 0u, transaction_id);
    bh_modbus_put_be16(out_buf + 2u, BH_MODBUS_TCP_PROTO_ID);
    bh_modbus_put_be16(out_buf + 4u, (uint16_t)mbap_length);
    out_buf[6] = unit_id;
    out_buf[7] = pdu->fc;
    if (pdu->data_len > 0u) {
        copy_bytes(out_buf + 8u, pdu->data, pdu->data_len);
    }
    *out_len = total;
    return BH_MODBUS_OK;
}

bh_modbus_status_t bh_modbus_tcp_decode(const uint8_t *buf,
                                        size_t len,
                                        bh_modbus_tcp_header_t *out_hdr,
                                        bh_modbus_pdu_t *out_pdu) {
    if (!buf || !out_hdr || !out_pdu) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    if (len < BH_MODBUS_TCP_MIN_ADU || len > BH_MODBUS_TCP_MAX_ADU) {
        return BH_MODBUS_ERR_BAD_LENGTH;
    }

    const uint16_t tx_id = bh_modbus_get_be16(buf + 0u);
    const uint16_t proto_id = bh_modbus_get_be16(buf + 2u);
    const uint16_t mbap_len = bh_modbus_get_be16(buf + 4u);
    const uint8_t unit_id = buf[6];

    if (proto_id != BH_MODBUS_TCP_PROTO_ID) {
        return BH_MODBUS_ERR_BAD_PROTO_ID;
    }
    /* mbap_len counts unit_id (1) + fc (1) + data (N); must match frame exactly. */
    if (mbap_len < 2u || (size_t)mbap_len + 6u != len) {
        return BH_MODBUS_ERR_BAD_LENGTH;
    }

    const size_t data_len = (size_t)mbap_len - 2u;
    if (data_len > BH_MODBUS_MAX_PDU_DATA) {
        return BH_MODBUS_ERR_BAD_LENGTH;
    }

    out_hdr->transaction_id = tx_id;
    out_hdr->protocol_id = proto_id;
    out_hdr->length = mbap_len;
    out_hdr->unit_id = unit_id;

    out_pdu->fc = buf[7];
    out_pdu->data_len = data_len;
    if (data_len > 0u) {
        copy_bytes(out_pdu->data, buf + 8u, data_len);
    }
    return BH_MODBUS_OK;
}
