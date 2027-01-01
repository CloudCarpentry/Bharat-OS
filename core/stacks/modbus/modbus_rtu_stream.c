#include "bharat/stacks/modbus/modbus.h"

static uint64_t rtu_elapsed(uint64_t now_ns, uint64_t then_ns, bool *regressed) {
    if (now_ns < then_ns) {
        if (regressed) {
            *regressed = true;
        }
        return 0u;
    }
    return now_ns - then_ns;
}

static void rtu_stream_clear(bh_modbus_rtu_stream_t *stream) {
    stream->buf_len = 0u;
    stream->last_byte_ns = 0u;
    stream->have_last_byte = false;
    stream->discarding = false;
    stream->frames_emitted = 0u;
    stream->frames_rejected = 0u;
    stream->crc_errors = 0u;
    stream->length_errors = 0u;
    stream->timing_errors = 0u;
    stream->oversized_errors = 0u;
    stream->events_dropped = 0u;
    stream->clock_errors = 0u;
    stream->event_head = 0u;
    stream->event_tail = 0u;
    stream->event_count = 0u;
}

static void rtu_stream_enqueue(bh_modbus_rtu_stream_t *stream,
                               bh_modbus_status_t status,
                               uint8_t unit_id,
                               const bh_modbus_pdu_t *pdu) {
    if (stream->event_count >= BH_MODBUS_RTU_STREAM_EVENT_CAP) {
        stream->events_dropped++;
        return;
    }
    bh_modbus_rtu_event_t *ev = &stream->events[stream->event_tail];
    ev->status = status;
    ev->unit_id = unit_id;
    if (pdu) {
        ev->pdu = *pdu;
    } else {
        ev->pdu.fc = 0u;
        ev->pdu.data_len = 0u;
    }
    stream->event_tail = (stream->event_tail + 1u) % BH_MODBUS_RTU_STREAM_EVENT_CAP;
    stream->event_count++;
}

static void rtu_stream_finalize(bh_modbus_rtu_stream_t *stream) {
    const size_t len = stream->buf_len;
    stream->buf_len = 0u;
    if (len == 0u) {
        return;
    }
    if (len < BH_MODBUS_RTU_MIN_ADU || len > BH_MODBUS_RTU_MAX_ADU) {
        stream->frames_rejected++;
        stream->length_errors++;
        rtu_stream_enqueue(stream, BH_MODBUS_ERR_BAD_LENGTH, 0u, NULL);
        return;
    }

    uint8_t unit_id = 0u;
    bh_modbus_pdu_t pdu = {0};
    const bh_modbus_status_t st = bh_modbus_rtu_decode(stream->buf, len, &unit_id, &pdu);
    if (st == BH_MODBUS_OK) {
        stream->frames_emitted++;
        rtu_stream_enqueue(stream, BH_MODBUS_OK, unit_id, &pdu);
    } else {
        stream->frames_rejected++;
        if (st == BH_MODBUS_ERR_BAD_CRC) {
            stream->crc_errors++;
        } else {
            stream->length_errors++;
        }
        rtu_stream_enqueue(stream, st, 0u, NULL);
    }
}

bh_modbus_status_t bh_modbus_rtu_timing(const bh_modbus_rtu_config_t *config,
                                        bh_modbus_rtu_timing_t *out_timing) {
    if (!config || !out_timing) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    if (config->baud_rate == 0u || config->baud_rate > BH_MODBUS_RTU_MAX_BAUD) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    if (config->stop_bits != 1u && config->stop_bits != 2u) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    if (config->parity != BH_MODBUS_PARITY_NONE &&
        config->parity != BH_MODBUS_PARITY_ODD &&
        config->parity != BH_MODBUS_PARITY_EVEN) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }

    uint64_t t15_ns;
    uint64_t t35_ns;
    if (config->baud_rate > 19200u) {
        t15_ns = 750000ULL;
        t35_ns = 1750000ULL;
    } else {
        const uint32_t char_bits = 1u + 8u +
                                   ((config->parity != BH_MODBUS_PARITY_NONE) ? 1u : 0u) +
                                   (uint32_t)config->stop_bits;
        const uint64_t baud = (uint64_t)config->baud_rate;
        /* 3.5e9 * 12 fits comfortably in uint64_t; ceil avoids under-waiting. */
        t15_ns = (1500000000ULL * (uint64_t)char_bits + baud - 1u) / baud;
        t35_ns = (3500000000ULL * (uint64_t)char_bits + baud - 1u) / baud;
        if (t15_ns == 0u) {
            t15_ns = 1u;
        }
        if (t35_ns == 0u) {
            t35_ns = 1u;
        }
    }
    out_timing->t15_ns = t15_ns;
    out_timing->t35_ns = t35_ns;
    return BH_MODBUS_OK;
}

bh_modbus_status_t bh_modbus_rtu_stream_init(bh_modbus_rtu_stream_t *stream,
                                             const bh_modbus_rtu_config_t *config) {
    if (!stream || !config) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    bh_modbus_rtu_timing_t timing;
    const bh_modbus_status_t st = bh_modbus_rtu_timing(config, &timing);
    if (st != BH_MODBUS_OK) {
        return st;
    }
    stream->config = *config;
    stream->timing = timing;
    rtu_stream_clear(stream);
    return BH_MODBUS_OK;
}

bh_modbus_status_t bh_modbus_rtu_stream_reset(bh_modbus_rtu_stream_t *stream) {
    if (!stream) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    rtu_stream_clear(stream);
    return BH_MODBUS_OK;
}

bh_modbus_status_t bh_modbus_rtu_stream_feed(bh_modbus_rtu_stream_t *stream,
                                             const uint8_t *data,
                                             size_t len,
                                             uint64_t now_ns) {
    if (!stream || (!data && len > 0u)) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    if (len == 0u) {
        return BH_MODBUS_OK;
    }
    if (stream->timing.t35_ns == 0u) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }

    if (stream->have_last_byte) {
        bool regressed = false;
        const uint64_t gap = rtu_elapsed(now_ns, stream->last_byte_ns, &regressed);
        if (regressed) {
            stream->clock_errors++;
        }
        if (stream->discarding) {
            if (gap >= stream->timing.t35_ns) {
                stream->discarding = false;
                stream->have_last_byte = false;
            } else {
                stream->last_byte_ns = now_ns;
                return BH_MODBUS_OK;
            }
        } else if (gap >= stream->timing.t35_ns) {
            rtu_stream_finalize(stream);
            stream->have_last_byte = false;
        } else if (gap > stream->timing.t15_ns && stream->buf_len > 0u) {
            /* Inter-character gap above t1.5 breaks the partial frame. */
            stream->buf_len = 0u;
            stream->timing_errors++;
            stream->frames_rejected++;
            rtu_stream_enqueue(stream, BH_MODBUS_ERR_BAD_FRAME, 0u, NULL);
            stream->have_last_byte = false;
        }
    }

    if (stream->discarding) {
        stream->last_byte_ns = now_ns;
        stream->have_last_byte = true;
        return BH_MODBUS_OK;
    }

    if (len > (size_t)BH_MODBUS_RTU_MAX_ADU - stream->buf_len) {
        /* Oversized frame; ignore bytes until the next t3.5 silent interval. */
        stream->buf_len = 0u;
        stream->frames_rejected++;
        stream->oversized_errors++;
        rtu_stream_enqueue(stream, BH_MODBUS_ERR_BAD_LENGTH, 0u, NULL);
        stream->discarding = true;
        stream->last_byte_ns = now_ns;
        stream->have_last_byte = true;
        return BH_MODBUS_OK;
    }

    for (size_t i = 0; i < len; i++) {
        stream->buf[stream->buf_len + i] = data[i];
    }
    stream->buf_len += len;
    stream->last_byte_ns = now_ns;
    stream->have_last_byte = true;
    return BH_MODBUS_OK;
}

bh_modbus_status_t bh_modbus_rtu_stream_advance(bh_modbus_rtu_stream_t *stream,
                                                uint64_t now_ns) {
    if (!stream) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    if (!stream->have_last_byte) {
        return BH_MODBUS_OK;
    }
    if (stream->timing.t35_ns == 0u) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    bool regressed = false;
    const uint64_t gap = rtu_elapsed(now_ns, stream->last_byte_ns, &regressed);
    if (regressed) {
        stream->clock_errors++;
        return BH_MODBUS_OK;
    }
    if (gap >= stream->timing.t35_ns) {
        if (stream->discarding) {
            stream->discarding = false;
        } else {
            rtu_stream_finalize(stream);
        }
        stream->have_last_byte = false;
    }
    return BH_MODBUS_OK;
}

bh_modbus_status_t bh_modbus_rtu_stream_next(bh_modbus_rtu_stream_t *stream,
                                             uint8_t *out_unit_id,
                                             bh_modbus_pdu_t *out_pdu) {
    if (!stream || !out_unit_id || !out_pdu) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    if (stream->event_count == 0u) {
        return BH_MODBUS_NEED_MORE;
    }
    const bh_modbus_rtu_event_t ev = stream->events[stream->event_head];
    stream->event_head = (stream->event_head + 1u) % BH_MODBUS_RTU_STREAM_EVENT_CAP;
    stream->event_count--;
    if (ev.status != BH_MODBUS_OK) {
        return ev.status;
    }
    *out_unit_id = ev.unit_id;
    *out_pdu = ev.pdu;
    return BH_MODBUS_OK;
}
