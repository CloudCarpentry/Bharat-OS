#include "bharat/stacks/mqtt/mqtt_client.h"

static void client_zero(void *ptr, size_t len) {
    uint8_t *p = (uint8_t *)ptr;
    for (size_t i = 0u; i < len; i++) {
        p[i] = 0u;
    }
}

static void client_copy(uint8_t *dst, const uint8_t *src, size_t len) {
    for (size_t i = 0u; i < len; i++) {
        dst[i] = src[i];
    }
}

static void client_settle_pending(bh_mqtt_client_t *c) {
    for (size_t i = 0u; i < c->max_pending; i++) {
        bh_mqtt_pending_entry_t *p = &c->pending[i];
        if (p->used && p->state == (uint8_t)BH_MQTT_DELIVERY_PENDING) {
            p->state = p->transmitted ? (uint8_t)BH_MQTT_DELIVERY_UNCERTAIN
                                      : (uint8_t)BH_MQTT_DELIVERY_FAILED;
        }
    }
}

static bool client_filter_equal(const bh_mqtt_subscription_entry_t *e,
                                 const char *filter,
                                 size_t filter_len) {
    if (!e->used || (size_t)e->filter_len != filter_len) {
        return false;
    }
    for (size_t i = 0u; i < filter_len; i++) {
        if (e->filter[i] != filter[i]) {
            return false;
        }
    }
    return true;
}

static size_t client_find_subscription(const bh_mqtt_client_t *c,
                                       const char *filter,
                                       size_t filter_len) {
    for (size_t i = 0u; i < c->max_subscriptions; i++) {
        if (client_filter_equal(&c->subscriptions[i], filter, filter_len)) {
            return i;
        }
    }
    return c->max_subscriptions;
}

static bool client_sub_terminal(uint8_t state) {
    return state == (uint8_t)BH_MQTT_SUBSCRIPTION_REJECTED ||
           state == (uint8_t)BH_MQTT_SUBSCRIPTION_INTERRUPTED ||
           state == (uint8_t)BH_MQTT_SUBSCRIPTION_STALE;
}

static void client_invalidate_subscriptions(bh_mqtt_client_t *c) {
    for (size_t i = 0u; i < c->max_subscriptions; i++) {
        bh_mqtt_subscription_entry_t *e = &c->subscriptions[i];
        if (!e->used) {
            continue;
        }
        if (e->state == (uint8_t)BH_MQTT_SUBSCRIPTION_PENDING ||
            e->state == (uint8_t)BH_MQTT_SUBSCRIPTION_UNSUBSCRIBING) {
            e->state = (uint8_t)BH_MQTT_SUBSCRIPTION_INTERRUPTED;
            e->packet_id = 0u;
        } else if (e->state == (uint8_t)BH_MQTT_SUBSCRIPTION_ACTIVE) {
            e->state = (uint8_t)BH_MQTT_SUBSCRIPTION_STALE;
            e->packet_id = 0u;
        }
    }
}

static void client_reset_io(bh_mqtt_client_t *c) {
    c->tx_head = 0u;
    c->tx_tail = 0u;
    c->tx_enqueued_total = 0u;
    c->tx_written_total = 0u;
    c->marker_count = 0u;
    c->connect_sent = false;
    c->ping_pending = false;
    c->ping_deadline_ms = 0u;
    c->rx_blocked = false;
    bh_mqtt_stream_reset(&c->stream);
}

static void client_close_transport(bh_mqtt_client_t *c) {
    if (c->transport_open) {
        if (c->transport.close) {
            c->transport.close(c->transport.ctx);
        }
        c->transport_open = false;
    }
}

static bh_mqtt_status_t client_fault(bh_mqtt_client_t *c, bh_mqtt_status_t err) {
    c->last_error = (err != BH_MQTT_OK) ? err : BH_MQTT_ERR_BAD_FRAME;
    client_settle_pending(c);
    client_invalidate_subscriptions(c);
    client_close_transport(c);
    client_reset_io(c);
    c->state = (uint8_t)BH_MQTT_CLIENT_FAULTED;
    c->reconnect_pending = false;
    c->deadline_ms = 0u;
    return c->last_error;
}

static bh_mqtt_status_t client_connection_lost(bh_mqtt_client_t *c,
                                               bh_mqtt_status_t err,
                                               uint64_t now,
                                               bool allow_reconnect) {
    c->last_error = (err != BH_MQTT_OK) ? err : BH_MQTT_ERR_TRANSPORT;
    client_settle_pending(c);
    client_invalidate_subscriptions(c);
    client_close_transport(c);
    client_reset_io(c);
    c->deadline_ms = 0u;

    if (allow_reconnect && c->max_reconnect_attempts > 0u &&
        c->reconnect_attempts < c->max_reconnect_attempts) {
        uint64_t delay = (uint64_t)c->reconnect_initial_ms;
        for (uint8_t i = 0u; i < c->reconnect_attempts; i++) {
            if (delay >= (uint64_t)c->reconnect_max_ms) {
                delay = (uint64_t)c->reconnect_max_ms;
                break;
            }
            delay *= 2u;
            if (delay > (uint64_t)c->reconnect_max_ms) {
                delay = (uint64_t)c->reconnect_max_ms;
            }
        }
        c->state = (uint8_t)BH_MQTT_CLIENT_DISCONNECTED;
        c->reconnect_pending = true;
        c->next_reconnect_ms = now + delay;
        return BH_MQTT_OK;
    }
    c->state = (uint8_t)BH_MQTT_CLIENT_FAULTED;
    c->reconnect_pending = false;
    return c->last_error;
}

static bool client_packet_id_in_use(const bh_mqtt_client_t *c, uint16_t id) {
    for (size_t i = 0u; i < c->max_pending; i++) {
        if (c->pending[i].used && c->pending[i].packet_id == id) {
            return true;
        }
    }
    for (size_t i = 0u; i < c->max_subscriptions; i++) {
        if (c->subscriptions[i].used && c->subscriptions[i].packet_id == id) {
            return true;
        }
    }
    return false;
}

static uint16_t client_allocate_packet_id(bh_mqtt_client_t *c) {
    uint16_t candidate = c->next_packet_id;
    if (candidate == 0u) {
        candidate = BH_MQTT_PACKET_ID_MIN;
    }
    for (uint32_t i = 0u; i < BH_MQTT_PACKET_ID_MAX; i++) {
        if (!client_packet_id_in_use(c, candidate)) {
            uint16_t next = candidate;
            if (next == BH_MQTT_PACKET_ID_MAX) {
                next = BH_MQTT_PACKET_ID_MIN;
            } else {
                next = (uint16_t)(next + 1u);
            }
            c->next_packet_id = next;
            return candidate;
        }
        if (candidate == BH_MQTT_PACKET_ID_MAX) {
            candidate = BH_MQTT_PACKET_ID_MIN;
        } else {
            candidate = (uint16_t)(candidate + 1u);
        }
    }
    return 0u;
}

static void client_tx_compact(bh_mqtt_client_t *c) {
    if (c->tx_head == 0u) {
        return;
    }
    if (c->tx_head == c->tx_tail) {
        c->tx_head = 0u;
        c->tx_tail = 0u;
        return;
    }
    const size_t used = c->tx_tail - c->tx_head;
    client_copy(c->tx_buffer, c->tx_buffer + c->tx_head, used);
    c->tx_head = 0u;
    c->tx_tail = used;
}

static void client_update_markers(bh_mqtt_client_t *c) {
    while (c->marker_count > 0u &&
           c->markers[0].end_offset <= c->tx_written_total) {
        const uint16_t id = c->markers[0].packet_id;
        for (size_t i = 1u; i < c->marker_count; i++) {
            c->markers[i - 1u] = c->markers[i];
        }
        c->marker_count--;
        for (size_t i = 0u; i < c->max_pending; i++) {
            if (c->pending[i].used && c->pending[i].packet_id == id) {
                if (c->pending[i].state == (uint8_t)BH_MQTT_DELIVERY_PENDING) {
                    c->pending[i].transmitted = true;
                }
                break;
            }
        }
    }
}

static bh_mqtt_status_t client_flush_tx(bh_mqtt_client_t *c, uint64_t now) {
    while (c->tx_head < c->tx_tail) {
        const size_t remaining = c->tx_tail - c->tx_head;
        size_t written = 0u;
        const bh_mqtt_io_status_t io = c->transport.write(
            c->transport.ctx, c->tx_buffer + c->tx_head, remaining, &written);
        if (written > remaining) {
            return BH_MQTT_ERR_TRANSPORT;
        }
        if (written > 0u) {
            c->tx_head += written;
            c->tx_written_total += (uint64_t)written;
            c->last_tx_ms = now;
            client_update_markers(c);
        }
        if (io == BH_MQTT_IO_WOULD_BLOCK) {
            break;
        }
        if (io == BH_MQTT_IO_CLOSED || io == BH_MQTT_IO_ERROR) {
            return BH_MQTT_ERR_TRANSPORT;
        }
        if (io != BH_MQTT_IO_OK) {
            return BH_MQTT_ERR_TRANSPORT;
        }
        if (written == 0u) {
            break; /* OK with no progress acts as backpressure. */
        }
    }
    if (c->tx_head == c->tx_tail) {
        c->tx_head = 0u;
        c->tx_tail = 0u;
        if (c->state == (uint8_t)BH_MQTT_CLIENT_CONNECTING && !c->connect_sent) {
            c->connect_sent = true;
        }
    }
    return BH_MQTT_OK;
}

static bh_mqtt_status_t client_handle_packet(bh_mqtt_client_t *c,
                                             const bh_mqtt_stream_packet_t *pkt,
                                             uint64_t now) {
    if (c->state == (uint8_t)BH_MQTT_CLIENT_CONNECTING) {
        if (pkt->type != BH_MQTT_PACKET_CONNACK) {
            return client_fault(c, BH_MQTT_ERR_UNEXPECTED_PACKET);
        }
        bh_mqtt_connack_t ack;
        bh_mqtt_status_t st = bh_mqtt_decode_connack(pkt->data, pkt->len, &ack);
        if (st != BH_MQTT_OK) {
            return client_fault(c, st);
        }
        if (ack.session_present) {
            /* CONNECT always requests a clean session. */
            return client_fault(c, BH_MQTT_ERR_BAD_FRAME);
        }
        if (ack.return_code != BH_MQTT_CONNACK_ACCEPTED) {
            return client_connection_lost(c, BH_MQTT_ERR_CONNACK_REJECTED, now, true);
        }
        c->state = (uint8_t)BH_MQTT_CLIENT_CONNECTED;
        c->last_error = BH_MQTT_OK;
        c->reconnect_attempts = 0u;
        c->last_tx_ms = now;
        c->ping_pending = false;
        c->ping_deadline_ms = 0u;
        c->deadline_ms = 0u;
        return BH_MQTT_OK;
    }

    if (c->state == (uint8_t)BH_MQTT_CLIENT_CONNECTED) {
        if (pkt->type == BH_MQTT_PACKET_PUBACK) {
            uint16_t id = 0u;
            const bh_mqtt_status_t st = bh_mqtt_decode_puback(pkt->data, pkt->len, &id);
            if (st != BH_MQTT_OK) {
                return client_fault(c, st);
            }
            for (size_t i = 0u; i < c->max_pending; i++) {
                bh_mqtt_pending_entry_t *p = &c->pending[i];
                if (p->used && p->packet_id == id) {
                    if (p->state == (uint8_t)BH_MQTT_DELIVERY_PENDING) {
                        p->state = (uint8_t)BH_MQTT_DELIVERY_ACKNOWLEDGED;
                        return BH_MQTT_OK;
                    }
                    /* Duplicate PUBACK for a slot already acknowledged. */
                    return client_fault(c, BH_MQTT_ERR_UNEXPECTED_PUBACK);
                }
            }
            return client_fault(c, BH_MQTT_ERR_UNEXPECTED_PUBACK);
        }
        if (pkt->type == BH_MQTT_PACKET_SUBACK) {
            uint16_t id = 0u;
            uint8_t codes[4];
            size_t count = 0u;
            bh_mqtt_status_t st = bh_mqtt_decode_suback(
                pkt->data, pkt->len, &id, codes, sizeof(codes), &count);
            if (st == BH_MQTT_ERR_BUFFER_TOO_SMALL) {
                return client_fault(c, BH_MQTT_ERR_UNEXPECTED_SUBACK);
            }
            if (st != BH_MQTT_OK) {
                return client_fault(c, st);
            }
            if (count != 1u) {
                return client_fault(c, BH_MQTT_ERR_UNEXPECTED_SUBACK);
            }
            size_t slot = c->max_subscriptions;
            for (size_t i = 0u; i < c->max_subscriptions; i++) {
                const bh_mqtt_subscription_entry_t *e = &c->subscriptions[i];
                if (e->used && e->packet_id == id &&
                    e->state == (uint8_t)BH_MQTT_SUBSCRIPTION_PENDING) {
                    slot = i;
                    break;
                }
            }
            if (slot == c->max_subscriptions) {
                return client_fault(c, BH_MQTT_ERR_UNEXPECTED_SUBACK);
            }
            bh_mqtt_subscription_entry_t *e = &c->subscriptions[slot];
            e->packet_id = 0u;
            if (codes[0] == 0x80u) {
                e->state = (uint8_t)BH_MQTT_SUBSCRIPTION_REJECTED;
                e->granted_qos = 0u;
                return BH_MQTT_OK;
            }
            if (codes[0] > e->requested_qos || codes[0] > 1u) {
                return client_fault(c, BH_MQTT_ERR_BAD_FRAME);
            }
            e->state = (uint8_t)BH_MQTT_SUBSCRIPTION_ACTIVE;
            e->granted_qos = codes[0];
            return BH_MQTT_OK;
        }
        if (pkt->type == BH_MQTT_PACKET_UNSUBACK) {
            uint16_t id = 0u;
            bh_mqtt_status_t st = bh_mqtt_decode_unsuback(pkt->data, pkt->len, &id);
            if (st != BH_MQTT_OK) {
                return client_fault(c, st);
            }
            size_t slot = c->max_subscriptions;
            for (size_t i = 0u; i < c->max_subscriptions; i++) {
                const bh_mqtt_subscription_entry_t *e = &c->subscriptions[i];
                if (e->used && e->packet_id == id &&
                    e->state == (uint8_t)BH_MQTT_SUBSCRIPTION_UNSUBSCRIBING) {
                    slot = i;
                    break;
                }
            }
            if (slot == c->max_subscriptions) {
                return client_fault(c, BH_MQTT_ERR_UNEXPECTED_UNSUBACK);
            }
            client_zero(&c->subscriptions[slot], sizeof(c->subscriptions[slot]));
            return BH_MQTT_OK;
        }
        if (pkt->type == BH_MQTT_PACKET_PINGRESP) {
            const bh_mqtt_status_t st = bh_mqtt_decode_pingresp(pkt->data, pkt->len);
            if (st != BH_MQTT_OK) {
                return client_fault(c, st);
            }
            if (!c->ping_pending) {
                return client_fault(c, BH_MQTT_ERR_UNEXPECTED_PACKET);
            }
            c->ping_pending = false;
            c->ping_deadline_ms = 0u;
            return BH_MQTT_OK;
        }
        return client_fault(c, BH_MQTT_ERR_UNEXPECTED_PACKET);
    }
    return BH_MQTT_ERR_UNEXPECTED_PACKET;
}

static bh_mqtt_status_t client_handle_publish(bh_mqtt_client_t *c,
                                              const bh_mqtt_stream_packet_t *pkt) {
    if (c->state != (uint8_t)BH_MQTT_CLIENT_CONNECTED) {
        return client_fault(c, BH_MQTT_ERR_UNEXPECTED_PACKET);
    }
    bh_mqtt_incoming_publish_t in;
    bh_mqtt_status_t st = bh_mqtt_decode_publish(pkt->data, pkt->len, &in);
    if (st != BH_MQTT_OK) {
        return client_fault(c, st);
    }
    if (in.qos == 1u && c->on_message) {
        client_tx_compact(c);
        if (c->tx_cap - c->tx_tail < 4u) {
            c->rx_blocked = true;
            return BH_MQTT_OK;
        }
    }
    bh_mqtt_rx_result_t result = BH_MQTT_RX_REJECTED;
    if (c->on_message) {
        bh_mqtt_rx_message_t msg = {
            .topic = in.topic,
            .topic_len = in.topic_len,
            .payload = in.payload,
            .payload_len = in.payload_len,
            .qos = in.qos,
            .dup = in.dup,
            .retain = in.retain,
            .packet_id = in.packet_id,
        };
        c->in_callback = true;
        result = c->on_message(c->app_ctx, &msg);
        c->in_callback = false;
        if (result == BH_MQTT_RX_NO_CAPACITY) {
            c->rx_blocked = true;
            return BH_MQTT_OK;
        }
    }
    if (result == BH_MQTT_RX_ACCEPTED && in.qos == 1u) {
        size_t len = 0u;
        const size_t free_space = c->tx_cap - c->tx_tail;
        st = bh_mqtt_encode_puback(in.packet_id,
                                   c->tx_buffer + c->tx_tail,
                                   free_space, &len);
        if (st != BH_MQTT_OK) {
            return client_fault(c, st);
        }
        c->tx_tail += len;
        c->tx_enqueued_total += (uint64_t)len;
    }
    st = bh_mqtt_stream_consume(&c->stream, pkt);
    if (st != BH_MQTT_OK) {
        return client_fault(c, st);
    }
    return BH_MQTT_OK;
}

static bh_mqtt_status_t client_drain_packets(bh_mqtt_client_t *c, uint64_t now) {
    c->rx_blocked = false;
    for (;;) {
        bh_mqtt_stream_packet_t pkt;
        bh_mqtt_status_t st = bh_mqtt_stream_peek(&c->stream, &pkt);
        if (st == BH_MQTT_NEED_MORE) {
            return BH_MQTT_OK;
        }
        if (st != BH_MQTT_OK) {
            return client_fault(c, st);
        }
        if (pkt.type == BH_MQTT_PACKET_PUBLISH) {
            st = client_handle_publish(c, &pkt);
            if (st != BH_MQTT_OK) {
                return st;
            }
            if (c->rx_blocked) {
                return BH_MQTT_OK;
            }
            continue;
        }
        st = bh_mqtt_stream_consume(&c->stream, &pkt);
        if (st != BH_MQTT_OK) {
            return client_fault(c, st);
        }
        const uint8_t before = c->state;
        st = client_handle_packet(c, &pkt, now);
        if (st != BH_MQTT_OK) {
            return st;
        }
        if (c->state != before) {
            return BH_MQTT_OK;
        }
    }
}

static bh_mqtt_status_t client_read_io(bh_mqtt_client_t *c, uint64_t now) {
    uint8_t chunk[64];
    const uint8_t start_state = c->state;
    size_t budget = c->rx_cap;

    for (;;) {
        bh_mqtt_status_t st = client_drain_packets(c, now);
        if (st != BH_MQTT_OK) {
            return st;
        }
        if (c->rx_blocked) {
            return BH_MQTT_OK;
        }
        if (c->state != start_state) {
            return BH_MQTT_OK;
        }
        if (budget == 0u) {
            return BH_MQTT_OK;
        }
        const size_t used = c->stream.tail - c->stream.head;
        const size_t avail = c->stream.buffer_cap - used;
        if (avail == 0u) {
            return client_fault(c, BH_MQTT_ERR_BAD_FRAME);
        }
        size_t want = sizeof(chunk);
        if (want > avail) {
            want = avail;
        }
        if (want > budget) {
            want = budget;
        }
        size_t got = 0u;
        const bh_mqtt_io_status_t io = c->transport.read(
            c->transport.ctx, chunk, want, &got);
        if (got > want) {
            return client_fault(c, BH_MQTT_ERR_TRANSPORT);
        }
        if (got > 0u) {
            size_t consumed = 0u;
            const bh_mqtt_status_t feed = bh_mqtt_stream_feed(
                &c->stream, chunk, got, &consumed);
            if (feed != BH_MQTT_OK || consumed != got) {
                return client_fault(c, BH_MQTT_ERR_BAD_FRAME);
            }
            budget -= got;
            st = client_drain_packets(c, now);
            if (st != BH_MQTT_OK) {
                return st;
            }
            if (c->rx_blocked) {
                return BH_MQTT_OK;
            }
            if (c->state != start_state) {
                return BH_MQTT_OK;
            }
        }
        if (io == BH_MQTT_IO_WOULD_BLOCK) {
            if (got == 0u) {
                return BH_MQTT_OK;
            }
            continue;
        }
        if (io == BH_MQTT_IO_CLOSED || io == BH_MQTT_IO_ERROR) {
            return client_connection_lost(c, BH_MQTT_ERR_TRANSPORT, now, true);
        }
        if (io != BH_MQTT_IO_OK) {
            return client_fault(c, BH_MQTT_ERR_TRANSPORT);
        }
        if (got == 0u) {
            return BH_MQTT_OK;
        }
    }
}

bh_mqtt_status_t bh_mqtt_client_init(bh_mqtt_client_t *client,
                                      const bh_mqtt_client_config_t *config) {
    if (!client || !config || !config->transport) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    client_zero(client, sizeof(*client));
    const bh_mqtt_transport_t *t = config->transport;
    if (!t->connect || !t->write || !t->read || !t->now_ms) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (!config->client_id || !config->rx_buffer || !config->tx_buffer) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (config->client_id_len == 0u ||
        config->client_id_len > BH_MQTT_CLIENT_ID_MAX_LEN) {
        return BH_MQTT_ERR_INVALID_CLIENT_ID;
    }
    if (config->max_packet_size < BH_MQTT_STREAM_MIN_CAPACITY ||
        (size_t)config->max_packet_size > BH_MQTT_MAX_PACKET_SIZE ||
        (size_t)config->max_packet_size > config->rx_cap ||
        (size_t)config->max_packet_size > config->tx_cap) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (config->connect_timeout_ms == 0u) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (config->keep_alive_s > 0u && config->pingresp_timeout_ms == 0u) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (config->max_pending == 0u ||
        config->max_pending > BH_MQTT_CLIENT_MAX_PENDING) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (config->max_subscriptions > BH_MQTT_CLIENT_MAX_SUBSCRIPTIONS) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (config->max_reconnect_attempts > 0u &&
        (config->reconnect_initial_ms == 0u ||
         config->reconnect_max_ms < config->reconnect_initial_ms)) {
        return BH_MQTT_ERR_INVALID_ARG;
    }

    client->transport = *t;
    client->client_id_len = config->client_id_len;
    client_copy((uint8_t *)client->client_id, (const uint8_t *)config->client_id,
                config->client_id_len);
    client->keep_alive_s = config->keep_alive_s;
    client->initial_packet_id = (config->initial_packet_id == 0u)
                                    ? (uint16_t)BH_MQTT_PACKET_ID_MIN
                                    : config->initial_packet_id;
    client->next_packet_id = client->initial_packet_id;
    client->max_packet_size = config->max_packet_size;
    client->connect_timeout_ms = config->connect_timeout_ms;
    client->pingresp_timeout_ms = config->pingresp_timeout_ms;
    client->reconnect_initial_ms = config->reconnect_initial_ms;
    client->reconnect_max_ms = config->reconnect_max_ms;
    client->max_reconnect_attempts = config->max_reconnect_attempts;
    client->max_pending = config->max_pending;
    client->max_subscriptions = config->max_subscriptions;
    client->app_ctx = config->app_ctx;
    client->on_message = config->on_message;
    client->rx_buffer = config->rx_buffer;
    client->rx_cap = config->rx_cap;
    client->tx_buffer = config->tx_buffer;
    client->tx_cap = config->tx_cap;
    client->state = (uint8_t)BH_MQTT_CLIENT_DISCONNECTED;
    client->last_error = BH_MQTT_OK;

    bh_mqtt_status_t st = bh_mqtt_stream_init_mode(
        &client->stream, config->rx_buffer, config->rx_cap,
        config->max_packet_size, BH_MQTT_STREAM_MODE_CLIENT);
    if (st != BH_MQTT_OK) {
        return st;
    }

    /* Validate the client ID and that the TX buffer can hold CONNECT by
     * using the existing codec into the (still empty) TX buffer. */
    const bh_mqtt_connect_t conn = {
        .client_id = client->client_id,
        .client_id_len = client->client_id_len,
        .keep_alive_s = client->keep_alive_s,
        .clean_session = true,
    };
    size_t probe_len = 0u;
    st = bh_mqtt_encode_connect(&conn, client->tx_buffer, client->tx_cap, &probe_len);
    if (st != BH_MQTT_OK) {
        return st;
    }
    client->initialized = true;
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_client_reset(bh_mqtt_client_t *client) {
    if (!client || !client->initialized) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (client->in_callback) {
        return BH_MQTT_ERR_INVALID_STATE;
    }
    client_close_transport(client);
    client_reset_io(client);
    client_zero(client->pending, sizeof(client->pending));
    client_zero(client->markers, sizeof(client->markers));
    client_zero(client->subscriptions, sizeof(client->subscriptions));
    client->state = (uint8_t)BH_MQTT_CLIENT_DISCONNECTED;
    client->last_error = BH_MQTT_OK;
    client->reconnect_pending = false;
    client->reconnect_attempts = 0u;
    client->next_packet_id = client->initial_packet_id;
    client->deadline_ms = 0u;
    client->next_reconnect_ms = 0u;
    client->last_tx_ms = 0u;
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_client_start(bh_mqtt_client_t *client) {
    if (!client || !client->initialized) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (client->in_callback) {
        return BH_MQTT_ERR_INVALID_STATE;
    }
    if (client->state != (uint8_t)BH_MQTT_CLIENT_DISCONNECTED &&
        client->state != (uint8_t)BH_MQTT_CLIENT_FAULTED) {
        return BH_MQTT_ERR_INVALID_STATE;
    }
    client_close_transport(client);
    client_settle_pending(client);
    client_reset_io(client);
    client->state = (uint8_t)BH_MQTT_CLIENT_CONNECTING;
    client->last_error = BH_MQTT_OK;
    client->reconnect_pending = false;
    client->reconnect_attempts = 0u;
    const uint64_t now = client->transport.now_ms(client->transport.ctx);
    client->deadline_ms = now + (uint64_t)client->connect_timeout_ms;
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_client_step(bh_mqtt_client_t *client) {
    if (!client || !client->initialized) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (client->in_callback) {
        return BH_MQTT_ERR_INVALID_STATE;
    }
    bh_mqtt_client_t *c = client;
    const uint64_t now = c->transport.now_ms(c->transport.ctx);

    if (c->state == (uint8_t)BH_MQTT_CLIENT_DISCONNECTED) {
        if (!c->reconnect_pending || now < c->next_reconnect_ms) {
            return BH_MQTT_OK;
        }
        c->reconnect_pending = false;
        c->reconnect_attempts++;
        client_reset_io(c);
        c->state = (uint8_t)BH_MQTT_CLIENT_CONNECTING;
        c->deadline_ms = now + (uint64_t)c->connect_timeout_ms;
    }

    if (c->state == (uint8_t)BH_MQTT_CLIENT_CONNECTING) {
        if (now >= c->deadline_ms) {
            return client_connection_lost(c, BH_MQTT_ERR_TIMEOUT, now, true);
        }
        if (!c->transport_open) {
            const bh_mqtt_io_status_t io = c->transport.connect(c->transport.ctx);
            if (io == BH_MQTT_IO_WOULD_BLOCK) {
                return BH_MQTT_OK;
            }
            if (io != BH_MQTT_IO_OK) {
                return client_connection_lost(c, BH_MQTT_ERR_TRANSPORT, now, true);
            }
            c->transport_open = true;
            c->tx_head = 0u;
            c->tx_tail = 0u;
            c->tx_enqueued_total = 0u;
            c->tx_written_total = 0u;
            c->marker_count = 0u;
            const bh_mqtt_connect_t conn = {
                .client_id = c->client_id,
                .client_id_len = c->client_id_len,
                .keep_alive_s = c->keep_alive_s,
                .clean_session = true,
            };
            size_t len = 0u;
            const bh_mqtt_status_t st = bh_mqtt_encode_connect(
                &conn, c->tx_buffer, c->tx_cap, &len);
            if (st != BH_MQTT_OK) {
                return client_fault(c, st);
            }
            c->tx_tail = len;
            c->tx_enqueued_total = (uint64_t)len;
        }
        if (!c->connect_sent) {
            const bh_mqtt_status_t st = client_flush_tx(c, now);
            if (st != BH_MQTT_OK) {
                return client_connection_lost(c, BH_MQTT_ERR_TRANSPORT, now, true);
            }
            if (!c->connect_sent) {
                return BH_MQTT_OK; /* transport backpressure */
            }
        }
        const bh_mqtt_status_t st = client_read_io(c, now);
        if (st != BH_MQTT_OK) {
            return st;
        }
        if (c->state == (uint8_t)BH_MQTT_CLIENT_CONNECTING &&
            now >= c->deadline_ms) {
            return client_connection_lost(c, BH_MQTT_ERR_TIMEOUT, now, true);
        }
        return BH_MQTT_OK;
    }

    if (c->state == (uint8_t)BH_MQTT_CLIENT_CONNECTED) {
        bh_mqtt_status_t st = client_read_io(c, now);
        if (st != BH_MQTT_OK) {
            return st;
        }
        if (c->state != (uint8_t)BH_MQTT_CLIENT_CONNECTED) {
            return BH_MQTT_OK;
        }
        if (c->keep_alive_s > 0u) {
            if (c->ping_pending) {
                if (now >= c->ping_deadline_ms) {
                    return client_connection_lost(c, BH_MQTT_ERR_TIMEOUT, now, true);
                }
            } else {
                const uint64_t interval = (uint64_t)c->keep_alive_s * 1000u;
                if (now - c->last_tx_ms >= interval) {
                    client_tx_compact(c);
                    const size_t free_space = c->tx_cap - c->tx_tail;
                    uint8_t ping[2];
                    size_t len = 0u;
                    if (bh_mqtt_encode_pingreq(ping, sizeof(ping), &len) == BH_MQTT_OK &&
                        len <= free_space) {
                        client_copy(c->tx_buffer + c->tx_tail, ping, len);
                        c->tx_tail += len;
                        c->tx_enqueued_total += (uint64_t)len;
                        c->ping_pending = true;
                        c->ping_deadline_ms = now + (uint64_t)c->pingresp_timeout_ms;
                    }
                }
            }
        }
        st = client_flush_tx(c, now);
        if (st != BH_MQTT_OK) {
            return client_connection_lost(c, BH_MQTT_ERR_TRANSPORT, now, true);
        }
        return BH_MQTT_OK;
    }

    if (c->state == (uint8_t)BH_MQTT_CLIENT_DISCONNECTING) {
        const bh_mqtt_status_t st = client_flush_tx(c, now);
        if (st != BH_MQTT_OK) {
            c->last_error = BH_MQTT_ERR_TRANSPORT;
            client_settle_pending(c);
            client_invalidate_subscriptions(c);
            client_close_transport(c);
            client_reset_io(c);
            c->state = (uint8_t)BH_MQTT_CLIENT_DISCONNECTED;
            c->reconnect_pending = false;
            return BH_MQTT_OK;
        }
        if (c->tx_head == c->tx_tail) {
            client_settle_pending(c);
            client_invalidate_subscriptions(c);
            client_close_transport(c);
            client_reset_io(c);
            c->state = (uint8_t)BH_MQTT_CLIENT_DISCONNECTED;
            c->last_error = BH_MQTT_OK;
            c->reconnect_pending = false;
        }
        return BH_MQTT_OK;
    }

    return c->last_error;
}

bh_mqtt_status_t bh_mqtt_client_disconnect(bh_mqtt_client_t *client) {
    if (!client || !client->initialized) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (client->in_callback) {
        return BH_MQTT_ERR_INVALID_STATE;
    }
    bh_mqtt_client_t *c = client;
    if (c->state == (uint8_t)BH_MQTT_CLIENT_DISCONNECTED ||
        c->state == (uint8_t)BH_MQTT_CLIENT_DISCONNECTING) {
        return BH_MQTT_OK;
    }
    if (c->state == (uint8_t)BH_MQTT_CLIENT_FAULTED) {
        return BH_MQTT_ERR_INVALID_STATE;
    }
    if (c->state == (uint8_t)BH_MQTT_CLIENT_CONNECTING) {
        client_settle_pending(c);
        client_invalidate_subscriptions(c);
        client_close_transport(c);
        client_reset_io(c);
        c->state = (uint8_t)BH_MQTT_CLIENT_DISCONNECTED;
        c->reconnect_pending = false;
        c->last_error = BH_MQTT_OK;
        return BH_MQTT_OK;
    }

    client_tx_compact(c);
    if (c->tx_cap - c->tx_tail < 2u) {
        return BH_MQTT_ERR_BUFFER_TOO_SMALL;
    }
    uint8_t discard[2];
    size_t len = 0u;
    const bh_mqtt_status_t st = bh_mqtt_encode_disconnect(discard, sizeof(discard), &len);
    if (st != BH_MQTT_OK) {
        return st;
    }
    client_copy(c->tx_buffer + c->tx_tail, discard, len);
    c->tx_tail += len;
    c->tx_enqueued_total += (uint64_t)len;
    c->state = (uint8_t)BH_MQTT_CLIENT_DISCONNECTING;
    c->ping_pending = false;
    c->ping_deadline_ms = 0u;
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_client_publish_qos0(bh_mqtt_client_t *client,
                                              const bh_mqtt_publish_t *publish) {
    if (!client || !client->initialized || !publish) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (client->in_callback) {
        return BH_MQTT_ERR_INVALID_STATE;
    }
    if (client->state != (uint8_t)BH_MQTT_CLIENT_CONNECTED) {
        return BH_MQTT_ERR_INVALID_STATE;
    }
    client_tx_compact(client);
    const size_t free_space = client->tx_cap - client->tx_tail;
    size_t len = 0u;
    const bh_mqtt_status_t st = bh_mqtt_encode_publish_qos0(
        publish, client->tx_buffer + client->tx_tail, free_space, &len);
    if (st != BH_MQTT_OK) {
        return st;
    }
    if (len > (size_t)client->max_packet_size) {
        return BH_MQTT_ERR_PACKET_TOO_LARGE;
    }
    client->tx_tail += len;
    client->tx_enqueued_total += (uint64_t)len;
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_client_publish_qos1(bh_mqtt_client_t *client,
                                              const bh_mqtt_publish_t *publish,
                                              uint16_t *out_packet_id) {
    if (!client || !client->initialized || !publish || !out_packet_id) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (client->in_callback) {
        return BH_MQTT_ERR_INVALID_STATE;
    }
    if (client->state != (uint8_t)BH_MQTT_CLIENT_CONNECTED) {
        return BH_MQTT_ERR_INVALID_STATE;
    }
    client_tx_compact(client);

    size_t slot = client->max_pending;
    for (size_t i = 0u; i < client->max_pending; i++) {
        if (!client->pending[i].used) {
            slot = i;
            break;
        }
    }
    if (slot == client->max_pending ||
        client->marker_count >= BH_MQTT_CLIENT_MAX_PENDING) {
        return BH_MQTT_ERR_EXHAUSTED;
    }

    const uint16_t saved_next = client->next_packet_id;
    const uint16_t packet_id = client_allocate_packet_id(client);
    if (packet_id < BH_MQTT_PACKET_ID_MIN) {
        client->next_packet_id = saved_next;
        return BH_MQTT_ERR_EXHAUSTED;
    }

    const size_t free_space = client->tx_cap - client->tx_tail;
    size_t len = 0u;
    const bh_mqtt_status_t st = bh_mqtt_encode_publish_qos1(
        publish, packet_id, false,
        client->tx_buffer + client->tx_tail, free_space, &len);
    if (st != BH_MQTT_OK) {
        client->next_packet_id = saved_next;
        return st;
    }
    if (len > (size_t)client->max_packet_size) {
        client->next_packet_id = saved_next;
        return BH_MQTT_ERR_PACKET_TOO_LARGE;
    }

    bh_mqtt_pending_entry_t *p = &client->pending[slot];
    p->used = true;
    p->packet_id = packet_id;
    p->state = (uint8_t)BH_MQTT_DELIVERY_PENDING;
    p->transmitted = false;

    client->tx_tail += len;
    client->tx_enqueued_total += (uint64_t)len;
    client->markers[client->marker_count].packet_id = packet_id;
    client->markers[client->marker_count].end_offset = client->tx_enqueued_total;
    client->marker_count++;

    *out_packet_id = packet_id;
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_client_delivery_state(const bh_mqtt_client_t *client,
                                                uint16_t packet_id,
                                                bh_mqtt_delivery_state_t *out_state) {
    if (!client || !client->initialized || !out_state) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    for (size_t i = 0u; i < client->max_pending; i++) {
        if (client->pending[i].used && client->pending[i].packet_id == packet_id) {
            *out_state = (bh_mqtt_delivery_state_t)client->pending[i].state;
            return BH_MQTT_OK;
        }
    }
    return BH_MQTT_ERR_NOT_FOUND;
}

bh_mqtt_status_t bh_mqtt_client_delivery_release(bh_mqtt_client_t *client,
                                                  uint16_t packet_id) {
    if (!client || !client->initialized) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (client->in_callback) {
        return BH_MQTT_ERR_INVALID_STATE;
    }
    for (size_t i = 0u; i < client->max_pending; i++) {
        bh_mqtt_pending_entry_t *p = &client->pending[i];
        if (p->used && p->packet_id == packet_id) {
            if (p->state == (uint8_t)BH_MQTT_DELIVERY_PENDING) {
                return BH_MQTT_ERR_INVALID_STATE;
            }
            p->used = false;
            p->packet_id = 0u;
            p->state = (uint8_t)BH_MQTT_DELIVERY_PENDING;
            p->transmitted = false;
            return BH_MQTT_OK;
        }
    }
    return BH_MQTT_ERR_NOT_FOUND;
}

bh_mqtt_status_t bh_mqtt_client_delivery_counts(const bh_mqtt_client_t *client,
                                                 uint16_t *out_pending,
                                                 uint16_t *out_acknowledged,
                                                 uint16_t *out_failed,
                                                 uint16_t *out_uncertain) {
    if (!client || !client->initialized) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    uint16_t pending = 0u;
    uint16_t acked = 0u;
    uint16_t failed = 0u;
    uint16_t uncertain = 0u;
    for (size_t i = 0u; i < client->max_pending; i++) {
        const bh_mqtt_pending_entry_t *p = &client->pending[i];
        if (!p->used) {
            continue;
        }
        switch ((bh_mqtt_delivery_state_t)p->state) {
            case BH_MQTT_DELIVERY_PENDING:
                pending++;
                break;
            case BH_MQTT_DELIVERY_ACKNOWLEDGED:
                acked++;
                break;
            case BH_MQTT_DELIVERY_FAILED:
                failed++;
                break;
            case BH_MQTT_DELIVERY_UNCERTAIN:
                uncertain++;
                break;
            default:
                break;
        }
    }
    if (out_pending) {
        *out_pending = pending;
    }
    if (out_acknowledged) {
        *out_acknowledged = acked;
    }
    if (out_failed) {
        *out_failed = failed;
    }
    if (out_uncertain) {
        *out_uncertain = uncertain;
    }
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_client_subscribe(bh_mqtt_client_t *client,
                                           const char *filter,
                                           size_t filter_len,
                                           uint8_t requested_qos,
                                           uint16_t *out_packet_id) {
    if (!client || !client->initialized || !filter || !out_packet_id) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (client->in_callback) {
        return BH_MQTT_ERR_INVALID_STATE;
    }
    if (client->state != (uint8_t)BH_MQTT_CLIENT_CONNECTED) {
        return BH_MQTT_ERR_INVALID_STATE;
    }
    if (requested_qos > 1u) {
        return BH_MQTT_ERR_UNSUPPORTED_QOS;
    }
    if (filter_len > BH_MQTT_SUBSCRIPTION_FILTER_MAX) {
        return BH_MQTT_ERR_BUFFER_TOO_SMALL;
    }
    bh_mqtt_status_t st = bh_mqtt_validate_topic_filter(filter, filter_len);
    if (st != BH_MQTT_OK) {
        return st;
    }
    if (client->max_subscriptions == 0u) {
        return BH_MQTT_ERR_EXHAUSTED;
    }

    size_t slot = client->max_subscriptions;
    const size_t existing = client_find_subscription(client, filter, filter_len);
    if (existing < client->max_subscriptions) {
        const bh_mqtt_subscription_entry_t *e = &client->subscriptions[existing];
        if (!client_sub_terminal(e->state)) {
            return BH_MQTT_ERR_INVALID_STATE;
        }
        slot = existing;
    } else {
        for (size_t i = 0u; i < client->max_subscriptions; i++) {
            if (!client->subscriptions[i].used) {
                slot = i;
                break;
            }
        }
    }
    if (slot == client->max_subscriptions) {
        return BH_MQTT_ERR_EXHAUSTED;
    }

    client_tx_compact(client);
    const uint16_t saved_next = client->next_packet_id;
    const uint16_t packet_id = client_allocate_packet_id(client);
    if (packet_id < BH_MQTT_PACKET_ID_MIN) {
        client->next_packet_id = saved_next;
        return BH_MQTT_ERR_EXHAUSTED;
    }
    const size_t free_space = client->tx_cap - client->tx_tail;
    size_t len = 0u;
    st = bh_mqtt_encode_subscribe(filter, filter_len, requested_qos, packet_id,
                                  client->tx_buffer + client->tx_tail,
                                  free_space, &len);
    if (st != BH_MQTT_OK) {
        client->next_packet_id = saved_next;
        return st;
    }
    if (len > (size_t)client->max_packet_size) {
        client->next_packet_id = saved_next;
        return BH_MQTT_ERR_PACKET_TOO_LARGE;
    }

    bh_mqtt_subscription_entry_t *e = &client->subscriptions[slot];
    client_zero(e, sizeof(*e));
    e->used = true;
    e->state = (uint8_t)BH_MQTT_SUBSCRIPTION_PENDING;
    e->requested_qos = requested_qos;
    e->granted_qos = 0u;
    e->packet_id = packet_id;
    e->filter_len = (uint16_t)filter_len;
    client_copy((uint8_t *)e->filter, (const uint8_t *)filter, filter_len);

    client->tx_tail += len;
    client->tx_enqueued_total += (uint64_t)len;
    *out_packet_id = packet_id;
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_client_unsubscribe(bh_mqtt_client_t *client,
                                             const char *filter,
                                             size_t filter_len,
                                             uint16_t *out_packet_id) {
    if (!client || !client->initialized || !filter || !out_packet_id) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (client->in_callback) {
        return BH_MQTT_ERR_INVALID_STATE;
    }
    if (client->state != (uint8_t)BH_MQTT_CLIENT_CONNECTED) {
        return BH_MQTT_ERR_INVALID_STATE;
    }
    if (filter_len > BH_MQTT_SUBSCRIPTION_FILTER_MAX) {
        return BH_MQTT_ERR_NOT_FOUND;
    }
    bh_mqtt_status_t st = bh_mqtt_validate_topic_filter(filter, filter_len);
    if (st != BH_MQTT_OK) {
        return st;
    }
    if (client->max_subscriptions == 0u) {
        return BH_MQTT_ERR_NOT_FOUND;
    }
    const size_t slot = client_find_subscription(client, filter, filter_len);
    if (slot == client->max_subscriptions) {
        return BH_MQTT_ERR_NOT_FOUND;
    }
    if (client->subscriptions[slot].state != (uint8_t)BH_MQTT_SUBSCRIPTION_ACTIVE) {
        return BH_MQTT_ERR_INVALID_STATE;
    }

    client_tx_compact(client);
    const uint16_t saved_next = client->next_packet_id;
    const uint16_t packet_id = client_allocate_packet_id(client);
    if (packet_id < BH_MQTT_PACKET_ID_MIN) {
        client->next_packet_id = saved_next;
        return BH_MQTT_ERR_EXHAUSTED;
    }
    const size_t free_space = client->tx_cap - client->tx_tail;
    size_t len = 0u;
    st = bh_mqtt_encode_unsubscribe(filter, filter_len, packet_id,
                                    client->tx_buffer + client->tx_tail,
                                    free_space, &len);
    if (st != BH_MQTT_OK) {
        client->next_packet_id = saved_next;
        return st;
    }
    if (len > (size_t)client->max_packet_size) {
        client->next_packet_id = saved_next;
        return BH_MQTT_ERR_PACKET_TOO_LARGE;
    }

    client->subscriptions[slot].state =
        (uint8_t)BH_MQTT_SUBSCRIPTION_UNSUBSCRIBING;
    client->subscriptions[slot].packet_id = packet_id;
    client->tx_tail += len;
    client->tx_enqueued_total += (uint64_t)len;
    *out_packet_id = packet_id;
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_client_subscription_state(const bh_mqtt_client_t *client,
                                                    const char *filter,
                                                    size_t filter_len,
                                                    bh_mqtt_subscription_state_t *out_state,
                                                    uint8_t *out_granted_qos) {
    if (!client || !client->initialized || !filter || filter_len == 0u || !out_state) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    const size_t slot = client_find_subscription(client, filter, filter_len);
    if (slot == client->max_subscriptions) {
        return BH_MQTT_ERR_NOT_FOUND;
    }
    const bh_mqtt_subscription_entry_t *e = &client->subscriptions[slot];
    *out_state = (bh_mqtt_subscription_state_t)e->state;
    if (out_granted_qos) {
        *out_granted_qos = e->granted_qos;
    }
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_client_subscription_clear(bh_mqtt_client_t *client,
                                                    const char *filter,
                                                    size_t filter_len) {
    if (!client || !client->initialized || !filter || filter_len == 0u) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    if (client->in_callback) {
        return BH_MQTT_ERR_INVALID_STATE;
    }
    const size_t slot = client_find_subscription(client, filter, filter_len);
    if (slot == client->max_subscriptions) {
        return BH_MQTT_ERR_NOT_FOUND;
    }
    if (!client_sub_terminal(client->subscriptions[slot].state)) {
        return BH_MQTT_ERR_INVALID_STATE;
    }
    client_zero(&client->subscriptions[slot], sizeof(client->subscriptions[slot]));
    return BH_MQTT_OK;
}

bh_mqtt_status_t bh_mqtt_client_subscription_counts(const bh_mqtt_client_t *client,
                                                     uint16_t *out_active,
                                                     uint16_t *out_pending,
                                                     uint16_t *out_rejected,
                                                     uint16_t *out_interrupted,
                                                     uint16_t *out_stale) {
    if (!client || !client->initialized) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    uint16_t active = 0u;
    uint16_t pending = 0u;
    uint16_t rejected = 0u;
    uint16_t interrupted = 0u;
    uint16_t stale = 0u;
    for (size_t i = 0u; i < client->max_subscriptions; i++) {
        const bh_mqtt_subscription_entry_t *e = &client->subscriptions[i];
        if (!e->used) {
            continue;
        }
        switch ((bh_mqtt_subscription_state_t)e->state) {
            case BH_MQTT_SUBSCRIPTION_PENDING:
            case BH_MQTT_SUBSCRIPTION_UNSUBSCRIBING:
                pending++;
                break;
            case BH_MQTT_SUBSCRIPTION_ACTIVE:
                active++;
                break;
            case BH_MQTT_SUBSCRIPTION_REJECTED:
                rejected++;
                break;
            case BH_MQTT_SUBSCRIPTION_INTERRUPTED:
                interrupted++;
                break;
            case BH_MQTT_SUBSCRIPTION_STALE:
                stale++;
                break;
            default:
                break;
        }
    }
    if (out_active) {
        *out_active = active;
    }
    if (out_pending) {
        *out_pending = pending;
    }
    if (out_rejected) {
        *out_rejected = rejected;
    }
    if (out_interrupted) {
        *out_interrupted = interrupted;
    }
    if (out_stale) {
        *out_stale = stale;
    }
    return BH_MQTT_OK;
}

bh_mqtt_client_state_t bh_mqtt_client_get_state(const bh_mqtt_client_t *client) {
    if (!client || !client->initialized) {
        return BH_MQTT_CLIENT_FAULTED;
    }
    return (bh_mqtt_client_state_t)client->state;
}

bh_mqtt_status_t bh_mqtt_client_get_last_error(const bh_mqtt_client_t *client) {
    if (!client || !client->initialized) {
        return BH_MQTT_ERR_INVALID_ARG;
    }
    return client->last_error;
}
