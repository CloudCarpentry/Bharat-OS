#include "bharat/stacks/mqtt/mqtt.h"

static void stream_copy(uint8_t *dst, const uint8_t *src, size_t n) {
    for (size_t i = 0u; i < n; i++) {
        dst[i] = src[i];
    }
}

static bh_mqtt_status_t stream_check_subset(uint8_t mode, const bh_mqtt_fixed_header_t *hdr) {
    if (mode == (uint8_t)BH_MQTT_STREAM_MODE_CLIENT) {
        switch (hdr->type) {
            case BH_MQTT_PACKET_CONNACK:
            case BH_MQTT_PACKET_PUBACK:
            case BH_MQTT_PACKET_UNSUBACK:
                return (hdr->remaining_length == 2u) ? BH_MQTT_OK : BH_MQTT_ERR_BAD_FRAME;
            case BH_MQTT_PACKET_SUBACK:
                return (hdr->remaining_length >= 3u) ? BH_MQTT_OK : BH_MQTT_ERR_BAD_FRAME;
            case BH_MQTT_PACKET_PINGRESP:
                return (hdr->remaining_length == 0u) ? BH_MQTT_OK : BH_MQTT_ERR_BAD_FRAME;
            case BH_MQTT_PACKET_PUBLISH:
                if (hdr->qos > 1u) {
                    return BH_MQTT_ERR_UNSUPPORTED_QOS;
                }
                if (hdr->qos == 1u) {
                    return (hdr->remaining_length >= 4u) ? BH_MQTT_OK : BH_MQTT_ERR_BAD_FRAME;
                }
                return (hdr->remaining_length >= 2u) ? BH_MQTT_OK : BH_MQTT_ERR_BAD_FRAME;
            default:
                return BH_MQTT_ERR_UNSUPPORTED_PACKET;
        }
    }
    switch (hdr->type) {
        case BH_MQTT_PACKET_CONNECT:
            /* Variable header is 10 bytes and the payload needs a 2-byte
             * client identifier length field at minimum. */
            return (hdr->remaining_length >= 12u) ? BH_MQTT_OK : BH_MQTT_ERR_BAD_FRAME;
        case BH_MQTT_PACKET_CONNACK:
            return (hdr->remaining_length == 2u) ? BH_MQTT_OK : BH_MQTT_ERR_BAD_FRAME;
        case BH_MQTT_PACKET_PUBLISH:
            if (hdr->qos != 0u) {
                return BH_MQTT_ERR_UNSUPPORTED_QOS;
            }
            return (hdr->remaining_length >= 2u) ? BH_MQTT_OK : BH_MQTT_ERR_BAD_FRAME;
        case BH_MQTT_PACKET_PINGREQ:
        case BH_MQTT_PACKET_PINGRESP:
        case BH_MQTT_PACKET_DISCONNECT:
            return (hdr->remaining_length == 0u) ? BH_MQTT_OK : BH_MQTT_ERR_BAD_FRAME;
        default:
            return BH_MQTT_ERR_UNSUPPORTED_PACKET;
    }
}

static void stream_clear(bh_mqtt_stream_t *stream) {
    stream->head = 0u;
    stream->tail = 0u;
    stream->packets_parsed = 0u;
    stream->packets_rejected = 0u;
    stream->bytes_consumed = 0u;
    stream->fault = BH_MQTT_OK;
}

static bh_mqtt_status_t stream_latch_fault(bh_mqtt_stream_t *stream, bh_mqtt_status_t fault) {
    stream->head = 0u;
    stream->tail = 0u;
    stream->packets_rejected++;
    stream->fault = (fault != BH_MQTT_OK) ? fault : BH_MQTT_ERR_BAD_FRAME;
    return stream->fault;
}

bh_mqtt_status_t bh_mqtt_stream_init_mode(bh_mqtt_stream_t *stream,
                                           uint8_t *buffer,
                                           size_t buffer_cap,
                                           size_t max_packet_size,
                                           bh_mqtt_stream_mode_t mode) {
    if (!stream || !buffer) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (buffer_cap < BH_MQTT_STREAM_MIN_CAPACITY ||
        max_packet_size < BH_MQTT_STREAM_MIN_CAPACITY ||
        max_packet_size > buffer_cap ||
        max_packet_size > BH_MQTT_MAX_PACKET_SIZE) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (mode != BH_MQTT_STREAM_MODE_SERVER && mode != BH_MQTT_STREAM_MODE_CLIENT) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    stream->buffer = buffer;
    stream->buffer_cap = buffer_cap;
    stream->max_packet_size = max_packet_size;
    stream->mode = (uint8_t)mode;
    stream_clear(stream);
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_stream_init(bh_mqtt_stream_t *stream,
                                      uint8_t *buffer,
                                      size_t buffer_cap,
                                      size_t max_packet_size) {
    return bh_mqtt_stream_init_mode(stream, buffer, buffer_cap, max_packet_size,
                                    BH_MQTT_STREAM_MODE_SERVER);
}

bh_mqtt_status_t bh_mqtt_stream_reset(bh_mqtt_stream_t *stream) {
    if (!stream || !stream->buffer) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    stream_clear(stream);
    return BH_MQTT_OK;
}

static void stream_compact(bh_mqtt_stream_t *stream) {
    if (stream->head == 0u) {
        return;
    }
    if (stream->head == stream->tail) {
        stream->head = 0u;
        stream->tail = 0u;
        return;
    }
    const size_t used = stream->tail - stream->head;
    stream_copy(stream->buffer, stream->buffer + stream->head, used);
    stream->head = 0u;
    stream->tail = used;
}

bh_mqtt_status_t bh_mqtt_stream_feed(bh_mqtt_stream_t *stream,
                                      const uint8_t *data,
                                      size_t len,
                                      size_t *consumed) {
    if (consumed) {
        *consumed = 0u;
    }
    if (!stream || !stream->buffer || (!data && len > 0u)) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (stream->fault != BH_MQTT_OK) {
        return BH_MQTT_ERR_STREAM_FAULT;
    }
    if (len == 0u) {
        return BH_MQTT_OK;
    }

    if (stream->head > 0u) {
        stream_compact(stream);
    }
    const size_t avail = stream->buffer_cap - stream->tail;
    const size_t take = (len < avail) ? len : avail;
    if (take > 0u) {
        stream_copy(stream->buffer + stream->tail, data, take);
        stream->tail += take;
    }
    if (consumed) {
        *consumed = take;
    }
    return (take == len) ? BH_MQTT_OK : BH_MQTT_ERR_BUFFER_TOO_SMALL;
}

bh_mqtt_status_t bh_mqtt_stream_peek(bh_mqtt_stream_t *stream,
                                      bh_mqtt_stream_packet_t *out_packet) {
    if (!stream || !stream->buffer || !out_packet) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (stream->fault != BH_MQTT_OK) {
        return BH_MQTT_ERR_STREAM_FAULT;
    }
    const size_t available = stream->tail - stream->head;
    if (available == 0u) {
        return BH_MQTT_NEED_MORE;
    }

    bh_mqtt_fixed_header_t hdr;
    const uint8_t *frame = stream->buffer + stream->head;
    bh_mqtt_status_t st = bh_mqtt_fixed_header_decode(frame, available,
                                                       stream->max_packet_size, &hdr);
    if (st == BH_MQTT_NEED_MORE) {
        return BH_MQTT_NEED_MORE;
    }
    if (st != BH_MQTT_OK) {
        return stream_latch_fault(stream, st);
    }
    st = stream_check_subset(stream->mode, &hdr);
    if (st != BH_MQTT_OK) {
        return stream_latch_fault(stream, st);
    }
    const size_t total = hdr.header_len + (size_t)hdr.remaining_length;
    if (available < total) {
        return BH_MQTT_NEED_MORE;
    }

    out_packet->type = hdr.type;
    out_packet->flags = hdr.flags;
    out_packet->dup = hdr.dup;
    out_packet->retain = hdr.retain;
    out_packet->qos = hdr.qos;
    out_packet->remaining_length = hdr.remaining_length;
    out_packet->data = frame;
    out_packet->len = total;
    out_packet->header_len = hdr.header_len;
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_stream_consume(bh_mqtt_stream_t *stream,
                                         const bh_mqtt_stream_packet_t *packet) {
    if (!stream || !stream->buffer || !packet || !packet->data) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (stream->fault != BH_MQTT_OK) {
        return BH_MQTT_ERR_STREAM_FAULT;
    }
    const size_t available = stream->tail - stream->head;
    if (packet->data != stream->buffer + stream->head ||
        packet->len == 0u || packet->len > available) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    const size_t total = packet->len;
    stream->head += total;
    if (stream->head == stream->tail) {
        stream->head = 0u;
        stream->tail = 0u;
    }
    stream->bytes_consumed += (uint64_t)total;
    stream->packets_parsed++;
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_stream_next(bh_mqtt_stream_t *stream,
                                      bh_mqtt_stream_packet_t *out_packet) {
    bh_mqtt_status_t st = bh_mqtt_stream_peek(stream, out_packet);
    if (st != BH_MQTT_OK) {
        return st;
    }
    return bh_mqtt_stream_consume(stream, out_packet);
}
