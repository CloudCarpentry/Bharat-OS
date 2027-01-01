#include "bharat/stacks/mqtt/mqtt.h"

static void mqtt_copy(uint8_t *dst, const uint8_t *src, size_t n) {
    for (size_t i = 0u; i < n; i++) {
        dst[i] = src[i];
    }
}

static void mqtt_put_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)((v >> 8) & 0xFFu);
    p[1] = (uint8_t)(v & 0xFFu);
}

static uint16_t mqtt_get_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

/* MQTT UTF-8 string validation: well-formed UTF-8, no U+0000, no surrogates,
 * no overlong encodings and no code points above U+10FFFF. */
static bool mqtt_utf8_valid(const uint8_t *s, size_t len) {
    size_t i = 0u;
    while (i < len) {
        const uint8_t b0 = s[i];
        if (b0 < 0x80u) {
            if (b0 == 0x00u) {
                return false;
            }
            i += 1u;
        } else if (b0 >= 0xC2u && b0 <= 0xDFu) {
            if (i + 1u >= len) {
                return false;
            }
            const uint8_t b1 = s[i + 1u];
            if ((b1 & 0xC0u) != 0x80u) {
                return false;
            }
            i += 2u;
        } else if (b0 == 0xE0u) {
            if (i + 2u >= len) {
                return false;
            }
            const uint8_t b1 = s[i + 1u];
            const uint8_t b2 = s[i + 2u];
            if (b1 < 0xA0u || b1 > 0xBFu || (b2 & 0xC0u) != 0x80u) {
                return false;
            }
            i += 3u;
        } else if (b0 >= 0xE1u && b0 <= 0xECu) {
            if (i + 2u >= len) {
                return false;
            }
            if ((s[i + 1u] & 0xC0u) != 0x80u || (s[i + 2u] & 0xC0u) != 0x80u) {
                return false;
            }
            i += 3u;
        } else if (b0 == 0xEDu) {
            if (i + 2u >= len) {
                return false;
            }
            /* 0xED 0xA0..0xBF encodes U+D800..U+DFFF (surrogates). */
            if (s[i + 1u] < 0x80u || s[i + 1u] > 0x9Fu ||
                (s[i + 2u] & 0xC0u) != 0x80u) {
                return false;
            }
            i += 3u;
        } else if (b0 >= 0xEEu && b0 <= 0xEFu) {
            if (i + 2u >= len) {
                return false;
            }
            if ((s[i + 1u] & 0xC0u) != 0x80u || (s[i + 2u] & 0xC0u) != 0x80u) {
                return false;
            }
            i += 3u;
        } else if (b0 == 0xF0u) {
            if (i + 3u >= len) {
                return false;
            }
            if (s[i + 1u] < 0x90u || s[i + 1u] > 0xBFu ||
                (s[i + 2u] & 0xC0u) != 0x80u || (s[i + 3u] & 0xC0u) != 0x80u) {
                return false;
            }
            i += 4u;
        } else if (b0 >= 0xF1u && b0 <= 0xF3u) {
            if (i + 3u >= len) {
                return false;
            }
            if ((s[i + 1u] & 0xC0u) != 0x80u || (s[i + 2u] & 0xC0u) != 0x80u ||
                (s[i + 3u] & 0xC0u) != 0x80u) {
                return false;
            }
            i += 4u;
        } else if (b0 == 0xF4u) {
            if (i + 3u >= len) {
                return false;
            }
            if (s[i + 1u] < 0x80u || s[i + 1u] > 0x8Fu ||
                (s[i + 2u] & 0xC0u) != 0x80u || (s[i + 3u] & 0xC0u) != 0x80u) {
                return false;
            }
            i += 4u;
        } else {
            return false;
        }
    }
    return true;
}

static bh_mqtt_status_t mqtt_validate_topic(const uint8_t *topic, size_t len) {
    if (!topic || len == 0u || len > BH_MQTT_MAX_STRING_LEN) {
        return BH_MQTT_ERR_INVALID_TOPIC;
    }
    if (!mqtt_utf8_valid(topic, len)) {
        return BH_MQTT_ERR_BAD_UTF8;
    }
    for (size_t i = 0u; i < len; i++) {
        if (topic[i] == '+' || topic[i] == '#') {
            return BH_MQTT_ERR_INVALID_TOPIC;
        }
    }
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_validate_topic_filter(const char *filter, size_t len) {
    if (!filter || len == 0u || len > BH_MQTT_MAX_STRING_LEN) {
        return BH_MQTT_ERR_INVALID_TOPIC;
    }
    const uint8_t *bytes = (const uint8_t *)filter;
    if (!mqtt_utf8_valid(bytes, len)) {
        return BH_MQTT_ERR_BAD_UTF8;
    }
    for (size_t i = 0u; i < len; i++) {
        const uint8_t c = bytes[i];
        if (c == '#') {
            /* '#' must be the final character and occupy a whole level. */
            if (i + 1u != len) {
                return BH_MQTT_ERR_INVALID_TOPIC;
            }
            if (i > 0u && bytes[i - 1u] != '/') {
                return BH_MQTT_ERR_INVALID_TOPIC;
            }
        } else if (c == '+') {
            /* '+' must occupy a whole level. */
            const bool prev_ok = (i == 0u) || (bytes[i - 1u] == '/');
            const bool next_ok = (i + 1u == len) || (bytes[i + 1u] == '/');
            if (!prev_ok || !next_ok) {
                return BH_MQTT_ERR_INVALID_TOPIC;
            }
        }
    }
    return BH_MQTT_OK;
}

static bh_mqtt_status_t mqtt_validate_client_id(const char *id, size_t len) {
    if (!id || len == 0u || len > BH_MQTT_CLIENT_ID_MAX_LEN) {
        return BH_MQTT_ERR_INVALID_CLIENT_ID;
    }
    for (size_t i = 0u; i < len; i++) {
        const unsigned char c = (unsigned char)id[i];
        const bool digit = (c >= '0' && c <= '9');
        const bool upper = (c >= 'A' && c <= 'Z');
        const bool lower = (c >= 'a' && c <= 'z');
        if (!(digit || upper || lower)) {
            return BH_MQTT_ERR_INVALID_CLIENT_ID;
        }
    }
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_remaining_length_encode(uint32_t value,
                                                  uint8_t out[4],
                                                  size_t *out_len) {
    if (!out || !out_len) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (value > BH_MQTT_MAX_REMAINING_LENGTH) {
        return BH_MQTT_ERR_OVERFLOW;
    }
    size_t n = 0u;
    do {
        uint8_t byte = (uint8_t)(value % 128u);
        value /= 128u;
        if (value > 0u) {
            byte |= 0x80u;
        }
        out[n] = byte;
        n++;
    } while (value > 0u);
    *out_len = n;
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_remaining_length_decode(const uint8_t *data,
                                                  size_t len,
                                                  uint32_t *out_value,
                                                  size_t *out_bytes) {
    if (!data || !out_value || !out_bytes) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    *out_value = 0u;
    *out_bytes = 0u;
    if (len == 0u) {
        return BH_MQTT_NEED_MORE;
    }
    uint32_t value = 0u;
    for (size_t i = 0u; i < 4u; i++) {
        if (i >= len) {
            return BH_MQTT_NEED_MORE;
        }
        const uint8_t byte = data[i];
        value |= (uint32_t)(byte & 0x7Fu) << (7u * i);
        if ((byte & 0x80u) == 0u) {
            if (i > 0u && byte == 0u) {
                /* Non-minimal encoding, for example 0x80 0x00. */
                return BH_MQTT_ERR_BAD_REMAINING_LENGTH;
            }
            *out_value = value;
            *out_bytes = i + 1u;
            return BH_MQTT_OK;
        }
        if (i == 3u) {
            return BH_MQTT_ERR_BAD_REMAINING_LENGTH;
        }
    }
    return BH_MQTT_ERR_BAD_REMAINING_LENGTH;
}

static bh_mqtt_status_t mqtt_validate_flags(uint8_t type, uint8_t flags) {
    if (type < 1u || type > 14u) {
        return BH_MQTT_ERR_BAD_FRAME;
    }
    if (type == BH_MQTT_PACKET_PUBLISH) {
        const uint8_t qos = (uint8_t)((flags >> 1) & 0x03u);
        if (qos == 3u) {
            return BH_MQTT_ERR_BAD_FRAME;
        }
        if (qos == 0u && (flags & 0x08u) != 0u) {
            return BH_MQTT_ERR_BAD_FRAME; /* DUP must be 0 for QoS 0 */
        }
        return BH_MQTT_OK;
    }
    if (type == BH_MQTT_PACKET_PUBREL ||
        type == BH_MQTT_PACKET_SUBSCRIBE ||
        type == BH_MQTT_PACKET_UNSUBSCRIBE) {
        return (flags == 0x02u) ? BH_MQTT_OK : BH_MQTT_ERR_BAD_FRAME;
    }
    return (flags == 0u) ? BH_MQTT_OK : BH_MQTT_ERR_BAD_FRAME;
}

static bh_mqtt_status_t mqtt_write_header(uint8_t type,
                                          uint8_t flags,
                                          uint32_t remaining_length,
                                          uint8_t *out,
                                          size_t out_cap,
                                          size_t *out_header_len) {
    uint8_t rl[4];
    size_t rl_len = 0u;
    bh_mqtt_status_t st = bh_mqtt_remaining_length_encode(remaining_length, rl, &rl_len);
    if (st != BH_MQTT_OK) {
        return st;
    }
    const size_t total_header = 1u + rl_len;
    if (out_cap < total_header) {
        return BH_MQTT_ERR_BUFFER_TOO_SMALL;
    }
    out[0] = (uint8_t)((uint8_t)(type << 4) | (uint8_t)(flags & 0x0Fu));
    mqtt_copy(out + 1u, rl, rl_len);
    *out_header_len = total_header;
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_fixed_header_decode(const uint8_t *data,
                                              size_t len,
                                              size_t max_packet_size,
                                              bh_mqtt_fixed_header_t *out_header) {
    if (!data || !out_header) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (max_packet_size == 0u) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (len == 0u) {
        return BH_MQTT_NEED_MORE;
    }
    const uint8_t b0 = data[0];
    const uint8_t type = (uint8_t)((b0 >> 4) & 0x0Fu);
    const uint8_t flags = (uint8_t)(b0 & 0x0Fu);
    bh_mqtt_status_t st = mqtt_validate_flags(type, flags);
    if (st != BH_MQTT_OK) {
        return st;
    }

    uint32_t remaining = 0u;
    size_t rl_len = 0u;
    st = bh_mqtt_remaining_length_decode(data + 1u, len - 1u, &remaining, &rl_len);
    if (st != BH_MQTT_OK) {
        return st;
    }
    const size_t header_len = 1u + rl_len;
    const size_t total = header_len + (size_t)remaining;
    if (total > max_packet_size) {
        return BH_MQTT_ERR_PACKET_TOO_LARGE;
    }

    out_header->type = (bh_mqtt_packet_type_t)type;
    out_header->flags = flags;
    out_header->dup = (type == BH_MQTT_PACKET_PUBLISH) && ((flags & 0x08u) != 0u);
    out_header->qos = (type == BH_MQTT_PACKET_PUBLISH) ? (uint8_t)((flags >> 1) & 0x03u) : 0u;
    out_header->retain = (type == BH_MQTT_PACKET_PUBLISH) && ((flags & 0x01u) != 0u);
    out_header->remaining_length = remaining;
    out_header->header_len = header_len;
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_encode_connect(const bh_mqtt_connect_t *connect,
                                         uint8_t *out,
                                         size_t out_cap,
                                         size_t *out_len) {
    if (!connect || !out || !out_len) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    bh_mqtt_status_t st = mqtt_validate_client_id(connect->client_id, connect->client_id_len);
    if (st != BH_MQTT_OK) {
        return st;
    }
    if (!connect->clean_session) {
        return BH_MQTT_ERR_UNSUPPORTED_FEATURE; /* persistent sessions unsupported */
    }
    if (connect->client_id_len > BH_MQTT_MAX_STRING_LEN) {
        return BH_MQTT_ERR_INVALID_CLIENT_ID;
    }
    const uint32_t remaining = 10u + 2u + (uint32_t)connect->client_id_len;
    if (remaining > BH_MQTT_MAX_REMAINING_LENGTH) {
        return BH_MQTT_ERR_OVERFLOW;
    }

    size_t header_len = 0u;
    st = mqtt_write_header((uint8_t)BH_MQTT_PACKET_CONNECT, 0u, remaining,
                           out, out_cap, &header_len);
    if (st != BH_MQTT_OK) {
        return st;
    }
    if (out_cap < header_len + (size_t)remaining) {
        return BH_MQTT_ERR_BUFFER_TOO_SMALL;
    }
    uint8_t *p = out + header_len;
    const uint8_t proto[] = {'M', 'Q', 'T', 'T'};
    mqtt_put_be16(p + 0u, (uint16_t)BH_MQTT_PROTOCOL_NAME_LEN);
    mqtt_copy(p + 2u, proto, BH_MQTT_PROTOCOL_NAME_LEN);
    p[6] = (uint8_t)BH_MQTT_PROTOCOL_LEVEL;
    p[7] = 0x02u; /* clean session bit only */
    mqtt_put_be16(p + 8u, connect->keep_alive_s);
    p += 10u;
    mqtt_put_be16(p, (uint16_t)connect->client_id_len);
    p += 2u;
    mqtt_copy(p, (const uint8_t *)connect->client_id, connect->client_id_len);
    *out_len = header_len + (size_t)remaining;
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_decode_connack(const uint8_t *packet,
                                         size_t len,
                                         bh_mqtt_connack_t *out) {
    if (!packet || !out) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    bh_mqtt_fixed_header_t hdr;
    bh_mqtt_status_t st = bh_mqtt_fixed_header_decode(packet, len, BH_MQTT_MAX_PACKET_SIZE, &hdr);
    if (st == BH_MQTT_NEED_MORE) {
        return BH_MQTT_ERR_TRUNCATED;
    }
    if (st != BH_MQTT_OK) {
        return st;
    }
    if (hdr.type != BH_MQTT_PACKET_CONNACK) {
        return BH_MQTT_ERR_BAD_FRAME;
    }
    if (hdr.remaining_length != 2u) {
        return BH_MQTT_ERR_BAD_FRAME;
    }
    const size_t total = hdr.header_len + 2u;
    if (len < total) {
        return BH_MQTT_ERR_TRUNCATED;
    }
    if (len > total) {
        return BH_MQTT_ERR_BAD_FRAME;
    }
    const uint8_t ack_flags = packet[hdr.header_len];
    const uint8_t return_code = packet[hdr.header_len + 1u];
    if ((ack_flags & 0xFEu) != 0u) {
        return BH_MQTT_ERR_BAD_FRAME; /* reserved bits must be 0 */
    }
    if (return_code > BH_MQTT_CONNACK_NOT_AUTHORIZED) {
        return BH_MQTT_ERR_BAD_FRAME;
    }
    const bool session_present = (ack_flags & 0x01u) != 0u;
    if (session_present && return_code != BH_MQTT_CONNACK_ACCEPTED) {
        return BH_MQTT_ERR_BAD_FRAME;
    }
    out->session_present = session_present;
    out->return_code = return_code;
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_encode_publish_qos0(const bh_mqtt_publish_t *publish,
                                              uint8_t *out,
                                              size_t out_cap,
                                              size_t *out_len) {
    if (!publish || !out || !out_len) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (publish->payload_len > 0u && !publish->payload) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    bh_mqtt_status_t st = mqtt_validate_topic((const uint8_t *)publish->topic, publish->topic_len);
    if (st != BH_MQTT_OK) {
        return st;
    }
    if (publish->payload_len > (size_t)BH_MQTT_MAX_REMAINING_LENGTH ||
        publish->topic_len > (size_t)BH_MQTT_MAX_REMAINING_LENGTH) {
        return BH_MQTT_ERR_OVERFLOW;
    }
    if (publish->payload_len >
        (size_t)BH_MQTT_MAX_REMAINING_LENGTH - 2u - publish->topic_len) {
        return BH_MQTT_ERR_OVERFLOW;
    }
    const uint32_t remaining =
        (uint32_t)(2u + publish->topic_len + publish->payload_len);

    const uint8_t flags = publish->retain ? 0x01u : 0x00u;
    size_t header_len = 0u;
    st = mqtt_write_header((uint8_t)BH_MQTT_PACKET_PUBLISH, flags, remaining,
                           out, out_cap, &header_len);
    if (st != BH_MQTT_OK) {
        return st;
    }
    if (out_cap < header_len + (size_t)remaining) {
        return BH_MQTT_ERR_BUFFER_TOO_SMALL;
    }
    uint8_t *p = out + header_len;
    mqtt_put_be16(p, (uint16_t)publish->topic_len);
    p += 2u;
    mqtt_copy(p, (const uint8_t *)publish->topic, publish->topic_len);
    p += publish->topic_len;
    if (publish->payload_len > 0u) {
        mqtt_copy(p, publish->payload, publish->payload_len);
    }
    *out_len = header_len + (size_t)remaining;
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_decode_publish_qos0(const uint8_t *packet,
                                              size_t len,
                                              bh_mqtt_publish_t *out) {
    if (!packet || !out) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    bh_mqtt_fixed_header_t hdr;
    bh_mqtt_status_t st = bh_mqtt_fixed_header_decode(packet, len, BH_MQTT_MAX_PACKET_SIZE, &hdr);
    if (st == BH_MQTT_NEED_MORE) {
        return BH_MQTT_ERR_TRUNCATED;
    }
    if (st != BH_MQTT_OK) {
        return st;
    }
    if (hdr.type != BH_MQTT_PACKET_PUBLISH) {
        return BH_MQTT_ERR_BAD_FRAME;
    }
    if (hdr.qos != 0u) {
        return BH_MQTT_ERR_UNSUPPORTED_QOS;
    }
    if (hdr.remaining_length < 2u) {
        return BH_MQTT_ERR_BAD_FRAME;
    }
    const size_t total = hdr.header_len + (size_t)hdr.remaining_length;
    if (len < total) {
        return BH_MQTT_ERR_TRUNCATED;
    }
    if (len > total) {
        return BH_MQTT_ERR_BAD_FRAME;
    }
    const uint8_t *body = packet + hdr.header_len;
    const uint16_t topic_len = mqtt_get_be16(body);
    if (topic_len == 0u) {
        return BH_MQTT_ERR_INVALID_TOPIC;
    }
    if ((uint32_t)topic_len > hdr.remaining_length - 2u) {
        return BH_MQTT_ERR_BAD_FRAME;
    }
    const uint8_t *topic = body + 2u;
    st = mqtt_validate_topic(topic, topic_len);
    if (st != BH_MQTT_OK) {
        return st;
    }
    out->topic = (const char *)topic;
    out->topic_len = (size_t)topic_len;
    out->payload = body + 2u + (size_t)topic_len;
    out->payload_len = (size_t)hdr.remaining_length - 2u - (size_t)topic_len;
    out->retain = hdr.retain;
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_encode_publish_qos1(const bh_mqtt_publish_t *publish,
                                              uint16_t packet_id,
                                              bool dup,
                                              uint8_t *out,
                                              size_t out_cap,
                                              size_t *out_len) {
    if (!publish || !out || !out_len) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (packet_id == 0u) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (publish->payload_len > 0u && !publish->payload) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    bh_mqtt_status_t st = mqtt_validate_topic((const uint8_t *)publish->topic, publish->topic_len);
    if (st != BH_MQTT_OK) {
        return st;
    }
    if (publish->payload_len > (size_t)BH_MQTT_MAX_REMAINING_LENGTH ||
        publish->topic_len > (size_t)BH_MQTT_MAX_REMAINING_LENGTH) {
        return BH_MQTT_ERR_OVERFLOW;
    }
    if (publish->payload_len >
        (size_t)BH_MQTT_MAX_REMAINING_LENGTH - 4u - publish->topic_len) {
        return BH_MQTT_ERR_OVERFLOW;
    }
    const uint32_t remaining =
        (uint32_t)(2u + publish->topic_len + 2u + publish->payload_len);

    uint8_t flags = 0x02u; /* QoS 1 */
    if (dup) {
        flags |= 0x08u;
    }
    if (publish->retain) {
        flags |= 0x01u;
    }
    size_t header_len = 0u;
    st = mqtt_write_header((uint8_t)BH_MQTT_PACKET_PUBLISH, flags, remaining,
                           out, out_cap, &header_len);
    if (st != BH_MQTT_OK) {
        return st;
    }
    if (out_cap < header_len + (size_t)remaining) {
        return BH_MQTT_ERR_BUFFER_TOO_SMALL;
    }
    uint8_t *p = out + header_len;
    mqtt_put_be16(p, (uint16_t)publish->topic_len);
    p += 2u;
    mqtt_copy(p, (const uint8_t *)publish->topic, publish->topic_len);
    p += publish->topic_len;
    mqtt_put_be16(p, packet_id);
    p += 2u;
    if (publish->payload_len > 0u) {
        mqtt_copy(p, publish->payload, publish->payload_len);
    }
    *out_len = header_len + (size_t)remaining;
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_decode_puback(const uint8_t *packet,
                                        size_t len,
                                        uint16_t *out_packet_id) {
    if (!packet || !out_packet_id) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    bh_mqtt_fixed_header_t hdr;
    bh_mqtt_status_t st = bh_mqtt_fixed_header_decode(packet, len, BH_MQTT_MAX_PACKET_SIZE, &hdr);
    if (st == BH_MQTT_NEED_MORE) {
        return BH_MQTT_ERR_TRUNCATED;
    }
    if (st != BH_MQTT_OK) {
        return st;
    }
    if (hdr.type != BH_MQTT_PACKET_PUBACK || hdr.remaining_length != 2u) {
        return BH_MQTT_ERR_BAD_FRAME;
    }
    const size_t total = hdr.header_len + 2u;
    if (len < total) {
        return BH_MQTT_ERR_TRUNCATED;
    }
    if (len > total) {
        return BH_MQTT_ERR_BAD_FRAME;
    }
    const uint16_t packet_id = mqtt_get_be16(packet + hdr.header_len);
    if (packet_id < BH_MQTT_PACKET_ID_MIN) {
        return BH_MQTT_ERR_BAD_FRAME;
    }
    *out_packet_id = packet_id;
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_encode_puback(uint16_t packet_id,
                                        uint8_t *out,
                                        size_t out_cap,
                                        size_t *out_len) {
    if (!out || !out_len) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (packet_id == 0u) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (out_cap < 4u) {
        return BH_MQTT_ERR_BUFFER_TOO_SMALL;
    }
    out[0] = (uint8_t)((uint8_t)BH_MQTT_PACKET_PUBACK << 4);
    out[1] = 0x02u;
    mqtt_put_be16(out + 2u, packet_id);
    *out_len = 4u;
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_decode_publish(const uint8_t *packet,
                                         size_t len,
                                         bh_mqtt_incoming_publish_t *out) {
    if (!packet || !out) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    bh_mqtt_fixed_header_t hdr;
    bh_mqtt_status_t st = bh_mqtt_fixed_header_decode(packet, len, BH_MQTT_MAX_PACKET_SIZE, &hdr);
    if (st == BH_MQTT_NEED_MORE) {
        return BH_MQTT_ERR_TRUNCATED;
    }
    if (st != BH_MQTT_OK) {
        return st;
    }
    if (hdr.type != BH_MQTT_PACKET_PUBLISH) {
        return BH_MQTT_ERR_BAD_FRAME;
    }
    if (hdr.qos == 2u) {
        return BH_MQTT_ERR_UNSUPPORTED_QOS;
    }
    if (hdr.qos > 1u) {
        return BH_MQTT_ERR_BAD_FRAME;
    }
    if (hdr.remaining_length < 2u) {
        return BH_MQTT_ERR_BAD_FRAME;
    }
    const size_t total = hdr.header_len + (size_t)hdr.remaining_length;
    if (len < total) {
        return BH_MQTT_ERR_TRUNCATED;
    }
    if (len > total) {
        return BH_MQTT_ERR_BAD_FRAME;
    }
    const uint8_t *body = packet + hdr.header_len;
    const uint16_t topic_len = mqtt_get_be16(body);
    if (topic_len == 0u) {
        return BH_MQTT_ERR_INVALID_TOPIC;
    }
    const size_t id_bytes = (hdr.qos == 1u) ? 2u : 0u;
    if ((uint32_t)topic_len > hdr.remaining_length - 2u ||
        (size_t)topic_len + 2u + id_bytes > (size_t)hdr.remaining_length) {
        return BH_MQTT_ERR_BAD_FRAME;
    }
    const uint8_t *topic = body + 2u;
    st = mqtt_validate_topic(topic, topic_len);
    if (st != BH_MQTT_OK) {
        return st;
    }
    uint16_t packet_id = 0u;
    size_t offset = 2u + (size_t)topic_len;
    if (hdr.qos == 1u) {
        packet_id = mqtt_get_be16(body + offset);
        if (packet_id < BH_MQTT_PACKET_ID_MIN) {
            return BH_MQTT_ERR_BAD_FRAME;
        }
        offset += 2u;
    }
    out->topic = (const char *)topic;
    out->topic_len = (size_t)topic_len;
    out->payload = body + offset;
    out->payload_len = (size_t)hdr.remaining_length - offset;
    out->qos = hdr.qos;
    out->dup = hdr.dup;
    out->retain = hdr.retain;
    out->packet_id = packet_id;
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_encode_subscribe(const char *filter,
                                           size_t filter_len,
                                           uint8_t requested_qos,
                                           uint16_t packet_id,
                                           uint8_t *out,
                                           size_t out_cap,
                                           size_t *out_len) {
    if (!filter || !out || !out_len) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (requested_qos > 1u) {
        return BH_MQTT_ERR_UNSUPPORTED_QOS;
    }
    if (packet_id < BH_MQTT_PACKET_ID_MIN) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    bh_mqtt_status_t st = bh_mqtt_validate_topic_filter(filter, filter_len);
    if (st != BH_MQTT_OK) {
        return st;
    }
    if (filter_len > (size_t)BH_MQTT_MAX_REMAINING_LENGTH - 5u) {
        return BH_MQTT_ERR_OVERFLOW;
    }
    const uint32_t remaining = (uint32_t)(2u + 2u + filter_len + 1u);
    size_t header_len = 0u;
    st = mqtt_write_header((uint8_t)BH_MQTT_PACKET_SUBSCRIBE, 0x02u, remaining,
                           out, out_cap, &header_len);
    if (st != BH_MQTT_OK) {
        return st;
    }
    if (out_cap < header_len + (size_t)remaining) {
        return BH_MQTT_ERR_BUFFER_TOO_SMALL;
    }
    uint8_t *p = out + header_len;
    mqtt_put_be16(p, packet_id);
    p += 2u;
    mqtt_put_be16(p, (uint16_t)filter_len);
    p += 2u;
    mqtt_copy(p, (const uint8_t *)filter, filter_len);
    p += filter_len;
    p[0] = requested_qos;
    *out_len = header_len + (size_t)remaining;
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_decode_suback(const uint8_t *packet,
                                        size_t len,
                                        uint16_t *out_packet_id,
                                        uint8_t *out_codes,
                                        size_t codes_cap,
                                        size_t *out_code_count) {
    if (!packet || !out_packet_id || !out_code_count) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    *out_code_count = 0u;
    bh_mqtt_fixed_header_t hdr;
    bh_mqtt_status_t st = bh_mqtt_fixed_header_decode(packet, len, BH_MQTT_MAX_PACKET_SIZE, &hdr);
    if (st == BH_MQTT_NEED_MORE) {
        return BH_MQTT_ERR_TRUNCATED;
    }
    if (st != BH_MQTT_OK) {
        return st;
    }
    if (hdr.type != BH_MQTT_PACKET_SUBACK || hdr.remaining_length < 3u) {
        return BH_MQTT_ERR_BAD_FRAME;
    }
    const size_t total = hdr.header_len + (size_t)hdr.remaining_length;
    if (len < total) {
        return BH_MQTT_ERR_TRUNCATED;
    }
    if (len > total) {
        return BH_MQTT_ERR_BAD_FRAME;
    }
    const uint8_t *body = packet + hdr.header_len;
    const uint16_t packet_id = mqtt_get_be16(body);
    if (packet_id < BH_MQTT_PACKET_ID_MIN) {
        return BH_MQTT_ERR_BAD_FRAME;
    }
    const size_t count = (size_t)hdr.remaining_length - 2u;
    if (count > 0u && (!out_codes || codes_cap < count)) {
        return BH_MQTT_ERR_BUFFER_TOO_SMALL;
    }
    for (size_t i = 0u; i < count; i++) {
        const uint8_t code = body[2u + i];
        if (code != 0x00u && code != 0x01u && code != 0x02u && code != 0x80u) {
            return BH_MQTT_ERR_BAD_FRAME;
        }
        out_codes[i] = code;
    }
    *out_packet_id = packet_id;
    *out_code_count = count;
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_encode_unsubscribe(const char *filter,
                                             size_t filter_len,
                                             uint16_t packet_id,
                                             uint8_t *out,
                                             size_t out_cap,
                                             size_t *out_len) {
    if (!filter || !out || !out_len) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (packet_id < BH_MQTT_PACKET_ID_MIN) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    bh_mqtt_status_t st = bh_mqtt_validate_topic_filter(filter, filter_len);
    if (st != BH_MQTT_OK) {
        return st;
    }
    if (filter_len > (size_t)BH_MQTT_MAX_REMAINING_LENGTH - 4u) {
        return BH_MQTT_ERR_OVERFLOW;
    }
    const uint32_t remaining = (uint32_t)(2u + 2u + filter_len);
    size_t header_len = 0u;
    st = mqtt_write_header((uint8_t)BH_MQTT_PACKET_UNSUBSCRIBE, 0x02u, remaining,
                           out, out_cap, &header_len);
    if (st != BH_MQTT_OK) {
        return st;
    }
    if (out_cap < header_len + (size_t)remaining) {
        return BH_MQTT_ERR_BUFFER_TOO_SMALL;
    }
    uint8_t *p = out + header_len;
    mqtt_put_be16(p, packet_id);
    p += 2u;
    mqtt_put_be16(p, (uint16_t)filter_len);
    p += 2u;
    mqtt_copy(p, (const uint8_t *)filter, filter_len);
    *out_len = header_len + (size_t)remaining;
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_decode_unsuback(const uint8_t *packet,
                                          size_t len,
                                          uint16_t *out_packet_id) {
    if (!packet || !out_packet_id) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    bh_mqtt_fixed_header_t hdr;
    bh_mqtt_status_t st = bh_mqtt_fixed_header_decode(packet, len, BH_MQTT_MAX_PACKET_SIZE, &hdr);
    if (st == BH_MQTT_NEED_MORE) {
        return BH_MQTT_ERR_TRUNCATED;
    }
    if (st != BH_MQTT_OK) {
        return st;
    }
    if (hdr.type != BH_MQTT_PACKET_UNSUBACK || hdr.remaining_length != 2u) {
        return BH_MQTT_ERR_BAD_FRAME;
    }
    const size_t total = hdr.header_len + 2u;
    if (len < total) {
        return BH_MQTT_ERR_TRUNCATED;
    }
    if (len > total) {
        return BH_MQTT_ERR_BAD_FRAME;
    }
    const uint16_t packet_id = mqtt_get_be16(packet + hdr.header_len);
    if (packet_id < BH_MQTT_PACKET_ID_MIN) {
        return BH_MQTT_ERR_BAD_FRAME;
    }
    *out_packet_id = packet_id;
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_encode_pingreq(uint8_t *out,
                                         size_t out_cap,
                                         size_t *out_len) {
    if (!out || !out_len) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (out_cap < 2u) {
        return BH_MQTT_ERR_BUFFER_TOO_SMALL;
    }
    out[0] = (uint8_t)((uint8_t)BH_MQTT_PACKET_PINGREQ << 4);
    out[1] = 0x00u;
    *out_len = 2u;
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_decode_pingresp(const uint8_t *packet, size_t len) {
    if (!packet) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    bh_mqtt_fixed_header_t hdr;
    bh_mqtt_status_t st = bh_mqtt_fixed_header_decode(packet, len, BH_MQTT_MAX_PACKET_SIZE, &hdr);
    if (st == BH_MQTT_NEED_MORE) {
        return BH_MQTT_ERR_TRUNCATED;
    }
    if (st != BH_MQTT_OK) {
        return st;
    }
    if (hdr.type != BH_MQTT_PACKET_PINGRESP) {
        return BH_MQTT_ERR_BAD_FRAME;
    }
    if (hdr.remaining_length != 0u || len != hdr.header_len) {
        return BH_MQTT_ERR_BAD_FRAME;
    }
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_encode_disconnect(uint8_t *out,
                                            size_t out_cap,
                                            size_t *out_len) {
    if (!out || !out_len) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (out_cap < 2u) {
        return BH_MQTT_ERR_BUFFER_TOO_SMALL;
    }
    out[0] = (uint8_t)((uint8_t)BH_MQTT_PACKET_DISCONNECT << 4);
    out[1] = 0x00u;
    *out_len = 2u;
    return BH_MQTT_OK;
}
