#include "bharat/stacks/modbus/modbus.h"

static void stream_copy(uint8_t *dst, const uint8_t *src, size_t n) {
    for (size_t i = 0; i < n; i++) {
        dst[i] = src[i];
    }
}

static void stream_compact(bh_modbus_tcp_stream_t *stream) {
    if (stream->head == 0u) {
        return;
    }
    if (stream->head == stream->tail) {
        stream->head = 0u;
        stream->tail = 0u;
        return;
    }
    const size_t used = stream->tail - stream->head;
    stream_copy(stream->buf, stream->buf + stream->head, used);
    stream->head = 0u;
    stream->tail = used;
}

static void stream_clear(bh_modbus_tcp_stream_t *stream) {
    stream->head = 0u;
    stream->tail = 0u;
    stream->frames_emitted = 0u;
    stream->frames_rejected = 0u;
    stream->fault = BH_MODBUS_OK;
}

static bh_modbus_status_t stream_latch_fault(bh_modbus_tcp_stream_t *stream,
                                             bh_modbus_status_t fault) {
    stream->head = 0u;
    stream->tail = 0u;
    stream->frames_rejected++;
    stream->fault = (fault != BH_MODBUS_OK) ? fault : BH_MODBUS_ERR_STREAM_FAULT;
    return stream->fault;
}

bh_modbus_status_t bh_modbus_tcp_stream_init(bh_modbus_tcp_stream_t *stream) {
    if (!stream) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    stream_clear(stream);
    return BH_MODBUS_OK;
}

bh_modbus_status_t bh_modbus_tcp_stream_reset(bh_modbus_tcp_stream_t *stream) {
    if (!stream) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    stream_clear(stream);
    return BH_MODBUS_OK;
}

bh_modbus_status_t bh_modbus_tcp_stream_feed(bh_modbus_tcp_stream_t *stream,
                                             const uint8_t *data,
                                             size_t len) {
    if (!stream || (!data && len > 0u)) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    if (stream->fault != BH_MODBUS_OK) {
        return BH_MODBUS_ERR_STREAM_FAULT;
    }
    if (len == 0u) {
        return BH_MODBUS_OK;
    }
    if (len > BH_MODBUS_TCP_STREAM_BUF_CAP) {
        return BH_MODBUS_ERR_BUFFER_TOO_SMALL;
    }
    if (BH_MODBUS_TCP_STREAM_BUF_CAP - stream->tail < len) {
        stream_compact(stream);
    }
    if (BH_MODBUS_TCP_STREAM_BUF_CAP - stream->tail < len) {
        /* Leave buffered bytes intact so the caller can drain and retry. */
        return BH_MODBUS_ERR_BUFFER_TOO_SMALL;
    }
    stream_copy(stream->buf + stream->tail, data, len);
    stream->tail += len;
    return BH_MODBUS_OK;
}

bh_modbus_status_t bh_modbus_tcp_stream_next(bh_modbus_tcp_stream_t *stream,
                                             bh_modbus_tcp_header_t *out_hdr,
                                             bh_modbus_pdu_t *out_pdu) {
    if (!stream || !out_hdr || !out_pdu) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    if (stream->fault != BH_MODBUS_OK) {
        return BH_MODBUS_ERR_STREAM_FAULT;
    }

    const size_t available = stream->tail - stream->head;
    /* Protocol ID and declared length live in the first 6 MBAP bytes. */
    if (available < 6u) {
        return BH_MODBUS_NEED_MORE;
    }

    const uint8_t *frame = stream->buf + stream->head;
    const uint16_t proto_id = bh_modbus_get_be16(frame + 2u);
    if (proto_id != BH_MODBUS_TCP_PROTO_ID) {
        return stream_latch_fault(stream, BH_MODBUS_ERR_BAD_PROTO_ID);
    }

    const uint16_t mbap_len = bh_modbus_get_be16(frame + 4u);
    /* length counts unit_id + PDU; minimum is unit + fc (2). */
    if (mbap_len < 2u || (size_t)mbap_len + 6u > BH_MODBUS_TCP_MAX_ADU) {
        return stream_latch_fault(stream, BH_MODBUS_ERR_BAD_LENGTH);
    }

    const size_t total = 6u + (size_t)mbap_len;
    if (available < total) {
        return BH_MODBUS_NEED_MORE;
    }

    const bh_modbus_status_t st = bh_modbus_tcp_decode(frame, total, out_hdr, out_pdu);
    if (st != BH_MODBUS_OK) {
        return stream_latch_fault(stream, st);
    }

    stream->head += total;
    if (stream->head == stream->tail) {
        stream->head = 0u;
        stream->tail = 0u;
    }
    stream->frames_emitted++;
    return BH_MODBUS_OK;
}
