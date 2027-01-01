#include "bharat/stacks/modbus/modbus.h"

bh_modbus_status_t bh_modbus_client_init_ex(bh_modbus_client_t *client,
                                            bh_modbus_mode_t mode,
                                            const bh_modbus_transport_t *transport,
                                            uint64_t timeout_ns,
                                            const bh_modbus_rtu_config_t *rtu_config) {
    if (!client || !transport || !transport->send || !transport->recv || !transport->now_ns) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    if (mode != BH_MODBUS_MODE_RTU && mode != BH_MODBUS_MODE_TCP) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    client->mode = mode;
    client->transport = *transport;
    client->next_tx_id = 1u;
    client->timeout_ns = timeout_ns;
    client->last_exception_code = 0u;
    client->session_faults = 0u;
    client->session_faulted = false;
    client->rtu_config = (bh_modbus_rtu_config_t){0};
    client->rtu_stream_enabled = false;
    bh_modbus_status_t st = bh_modbus_tcp_stream_init(&client->tcp_stream);
    if (st != BH_MODBUS_OK) {
        return st;
    }
    if (mode == BH_MODBUS_MODE_RTU && rtu_config) {
        st = bh_modbus_rtu_stream_init(&client->rtu_stream, rtu_config);
        if (st != BH_MODBUS_OK) {
            return st;
        }
        client->rtu_config = *rtu_config;
        client->rtu_stream_enabled = true;
    } else {
        client->rtu_stream = (bh_modbus_rtu_stream_t){0};
    }
    return BH_MODBUS_OK;
}

bh_modbus_status_t bh_modbus_client_init(bh_modbus_client_t *client,
                                         bh_modbus_mode_t mode,
                                         const bh_modbus_transport_t *transport,
                                         uint64_t timeout_ns) {
    return bh_modbus_client_init_ex(client, mode, transport, timeout_ns, NULL);
}

bh_modbus_status_t bh_modbus_client_reset_session(bh_modbus_client_t *client) {
    if (!client) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    const bh_modbus_status_t st = bh_modbus_tcp_stream_reset(&client->tcp_stream);
    if (st != BH_MODBUS_OK) {
        return st;
    }
    if (client->rtu_stream_enabled) {
        (void)bh_modbus_rtu_stream_reset(&client->rtu_stream);
    }
    if (client->transport.session_invalidate) {
        client->transport.session_invalidate(client->transport.ctx);
    }
    client->session_faulted = false;
    client->last_exception_code = 0u;
    return BH_MODBUS_OK;
}

/* After an ambiguous TCP failure, discarding only the local parser buffer is
 * not enough: the transport may still hold stale bytes. Ask the transport to
 * discard the connection. If there is no invalidation hook, latch a session
 * fault so new requests fail closed until reset_session() is called. */
static void client_invalidate_tcp_session(bh_modbus_client_t *client) {
    client->session_faults++;
    client->session_faulted = true;
    (void)bh_modbus_tcp_stream_reset(&client->tcp_stream);
    if (client->transport.session_invalidate) {
        client->transport.session_invalidate(client->transport.ctx);
        client->session_faulted = false;
    }
}

static bh_modbus_status_t client_exchange(bh_modbus_client_t *client,
                                          uint8_t unit_id,
                                          const bh_modbus_pdu_t *req,
                                          bh_modbus_pdu_t *resp) {
    uint8_t tx_buf[BH_MODBUS_TCP_MAX_ADU];
    uint8_t rx_buf[BH_MODBUS_TCP_MAX_ADU];
    size_t tx_len = 0u;
    size_t rx_len = 0u;
    const uint16_t tx_id = client->next_tx_id++;

    client->last_exception_code = 0u;

    if (client->mode == BH_MODBUS_MODE_TCP && client->session_faulted) {
        return BH_MODBUS_ERR_SESSION_FAULT;
    }

    bh_modbus_status_t st;
    if (client->mode == BH_MODBUS_MODE_RTU) {
        st = bh_modbus_rtu_encode(unit_id, req, tx_buf, sizeof(tx_buf), &tx_len);
    } else {
        st = bh_modbus_tcp_encode(tx_id, unit_id, req, tx_buf, sizeof(tx_buf), &tx_len);
    }
    if (st != BH_MODBUS_OK) {
        return st;
    }

    const uint64_t start_ns = client->transport.now_ns(client->transport.ctx);
    const uint64_t deadline_ns = (UINT64_MAX - start_ns < client->timeout_ns)
                                     ? UINT64_MAX
                                     : start_ns + client->timeout_ns;

    const int send_rc = client->transport.send_deadline
                            ? client->transport.send_deadline(client->transport.ctx, tx_buf, tx_len, deadline_ns)
                            : client->transport.send(client->transport.ctx, tx_buf, tx_len);
    if (send_rc != 0) {
        bh_modbus_status_t send_err = BH_MODBUS_ERR_TRANSPORT;
        if (client->transport.now_ns(client->transport.ctx) >= deadline_ns) {
            send_err = BH_MODBUS_ERR_TIMEOUT;
        }
        if (client->mode == BH_MODBUS_MODE_TCP) {
            client_invalidate_tcp_session(client);
        }
        return send_err;
    }

    if (client->mode == BH_MODBUS_MODE_RTU && client->rtu_stream_enabled) {
        /* Bounded RTU stream path: frames are delimited by t3.5 silence and
         * validated by the portable stream assembler. Discard any stale
         * partial bytes/events from an earlier failed exchange (one
         * outstanding request per client) without clearing statistics. */
        client->rtu_stream.buf_len = 0u;
        client->rtu_stream.have_last_byte = false;
        client->rtu_stream.discarding = false;
        client->rtu_stream.event_head = 0u;
        client->rtu_stream.event_tail = 0u;
        client->rtu_stream.event_count = 0u;

        bool got_resp = false;
        for (;;) {
            uint64_t now_ns = client->transport.now_ns(client->transport.ctx);
            st = bh_modbus_rtu_stream_advance(&client->rtu_stream, now_ns);
            if (st != BH_MODBUS_OK) {
                return st;
            }
            for (;;) {
                uint8_t rx_unit = 0u;
                bh_modbus_pdu_t ev_pdu = {0};
                const bh_modbus_status_t ev = bh_modbus_rtu_stream_next(&client->rtu_stream,
                                                                       &rx_unit, &ev_pdu);
                if (ev == BH_MODBUS_NEED_MORE) {
                    break;
                }
                if (ev != BH_MODBUS_OK) {
                    return ev;
                }
                if (rx_unit != unit_id) {
                    return BH_MODBUS_ERR_BAD_UNIT_ID;
                }
                *resp = ev_pdu;
                got_resp = true;
                break;
            }
            if (got_resp) {
                break;
            }
            if (now_ns >= deadline_ns) {
                return BH_MODBUS_ERR_TIMEOUT;
            }

            uint64_t wait_deadline = deadline_ns;
            const bool awaiting_silence = client->rtu_stream.have_last_byte;
            if (awaiting_silence) {
                const uint64_t t35 = client->rtu_stream.timing.t35_ns;
                const uint64_t frame_dl = (UINT64_MAX - client->rtu_stream.last_byte_ns < t35)
                                              ? UINT64_MAX
                                              : client->rtu_stream.last_byte_ns + t35;
                if (frame_dl <= now_ns) {
                    continue; /* next iteration finalizes the frame */
                }
                if (frame_dl < wait_deadline) {
                    wait_deadline = frame_dl;
                }
            }

            rx_len = 0u;
            const int rc = client->transport.recv(client->transport.ctx, rx_buf, sizeof(rx_buf),
                                                  &rx_len, wait_deadline);
            now_ns = client->transport.now_ns(client->transport.ctx);
            if (rc < 0) {
                if (now_ns >= deadline_ns) {
                    return BH_MODBUS_ERR_TIMEOUT;
                }
                if (awaiting_silence && now_ns >= wait_deadline) {
                    /* t3.5 silence reached: let advance() finalize/flag the
                     * partial frame and return its validation result. */
                    continue;
                }
                return BH_MODBUS_ERR_TRANSPORT;
            }
            if (rx_len > sizeof(rx_buf) || rx_len == 0u) {
                return BH_MODBUS_ERR_TRANSPORT;
            }
            st = bh_modbus_rtu_stream_feed(&client->rtu_stream, rx_buf, rx_len, now_ns);
            if (st != BH_MODBUS_OK) {
                return st;
            }
        }
    } else if (client->mode == BH_MODBUS_MODE_RTU) {
        const int rc = client->transport.recv(client->transport.ctx, rx_buf, sizeof(rx_buf), &rx_len, deadline_ns);
        if (rc < 0) {
            const uint64_t now_ns = client->transport.now_ns(client->transport.ctx);
            if (now_ns >= deadline_ns) {
                return BH_MODBUS_ERR_TIMEOUT;
            }
            return BH_MODBUS_ERR_TRANSPORT;
        }
        if (client->transport.now_ns(client->transport.ctx) > deadline_ns) {
            return BH_MODBUS_ERR_TIMEOUT;
        }
        uint8_t rx_unit = 0u;
        st = bh_modbus_rtu_decode(rx_buf, rx_len, &rx_unit, resp);
        if (st != BH_MODBUS_OK) {
            return st;
        }
        if (rx_unit != unit_id) {
            return BH_MODBUS_ERR_BAD_UNIT_ID;
        }
    } else {
        /* A TCP transport may deliver partial frames or several frames at once.
         * Reset per exchange: this client has one outstanding request, so any
         * bytes left from an earlier exchange are stale. */
        st = bh_modbus_tcp_stream_reset(&client->tcp_stream);
        if (st != BH_MODBUS_OK) {
            return st;
        }
        bh_modbus_tcp_header_t hdr;
        for (;;) {
            rx_len = 0u;
            const int rc = client->transport.recv(client->transport.ctx, rx_buf, sizeof(rx_buf), &rx_len, deadline_ns);
            if (rc < 0) {
                const uint64_t now_ns = client->transport.now_ns(client->transport.ctx);
                client_invalidate_tcp_session(client);
                if (now_ns >= deadline_ns) {
                    return BH_MODBUS_ERR_TIMEOUT;
                }
                return BH_MODBUS_ERR_TRANSPORT;
            }
            if (client->transport.now_ns(client->transport.ctx) > deadline_ns) {
                client_invalidate_tcp_session(client);
                return BH_MODBUS_ERR_TIMEOUT;
            }
            if (rx_len > sizeof(rx_buf)) {
                client_invalidate_tcp_session(client);
                return BH_MODBUS_ERR_TRANSPORT;
            }
            st = bh_modbus_tcp_stream_feed(&client->tcp_stream, rx_buf, rx_len);
            if (st != BH_MODBUS_OK) {
                client_invalidate_tcp_session(client);
                return st;
            }
            st = bh_modbus_tcp_stream_next(&client->tcp_stream, &hdr, resp);
            if (st == BH_MODBUS_OK) {
                /* One outstanding request: any bytes after the response are
                 * an unexpected additional response and make the stream
                 * ambiguous. Reconnect before accepting new data. */
                if (client->tcp_stream.head != client->tcp_stream.tail) {
                    client_invalidate_tcp_session(client);
                    return BH_MODBUS_ERR_BAD_FRAME;
                }
                break;
            }
            if (st != BH_MODBUS_NEED_MORE) {
                client_invalidate_tcp_session(client);
                return st;
            }
            if (rx_len == 0u) {
                client_invalidate_tcp_session(client);
                return BH_MODBUS_ERR_TRANSPORT;
            }
        }
        if (hdr.transaction_id != tx_id) {
            client_invalidate_tcp_session(client);
            return BH_MODBUS_ERR_BAD_TX_ID;
        }
        if (hdr.unit_id != unit_id) {
            client_invalidate_tcp_session(client);
            return BH_MODBUS_ERR_BAD_UNIT_ID;
        }
    }

    if (resp->fc == (uint8_t)(req->fc | BH_MODBUS_FC_EXCEPTION_BIT)) {
        if (resp->data_len != 1u) {
            if (client->mode == BH_MODBUS_MODE_TCP) {
                client_invalidate_tcp_session(client);
            }
            return BH_MODBUS_ERR_BAD_FRAME;
        }
        client->last_exception_code = resp->data[0];
        return BH_MODBUS_ERR_EXCEPTION;
    }
    if (resp->fc != req->fc) {
        if (client->mode == BH_MODBUS_MODE_TCP) {
            client_invalidate_tcp_session(client);
        }
        return BH_MODBUS_ERR_BAD_FRAME;
    }
    return BH_MODBUS_OK;
}

bh_modbus_status_t bh_modbus_client_read_regs(bh_modbus_client_t *client,
                                              uint8_t unit_id,
                                              uint8_t fc,
                                              uint16_t start_addr,
                                              uint16_t quantity,
                                              uint16_t *out_regs) {
    if (!client || !out_regs) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    if (fc != BH_MODBUS_FC_READ_HOLDING_REGS && fc != BH_MODBUS_FC_READ_INPUT_REGS) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    if (quantity < 1u || quantity > BH_MODBUS_MAX_REGS_READ) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }

    bh_modbus_pdu_t req = {0};
    bh_modbus_pdu_t resp = {0};
    req.fc = fc;
    bh_modbus_put_be16(req.data + 0u, start_addr);
    bh_modbus_put_be16(req.data + 2u, quantity);
    req.data_len = 4u;

    const bh_modbus_status_t st = client_exchange(client, unit_id, &req, &resp);
    if (st != BH_MODBUS_OK) {
        return st;
    }
    const size_t expected_bytes = (size_t)quantity * 2u;
    if (resp.data_len != 1u + expected_bytes || resp.data[0] != expected_bytes) {
        return BH_MODBUS_ERR_BAD_LENGTH;
    }
    for (uint16_t i = 0; i < quantity; i++) {
        out_regs[i] = bh_modbus_get_be16(resp.data + 1u + ((size_t)i * 2u));
    }
    return BH_MODBUS_OK;
}

bh_modbus_status_t bh_modbus_client_read_bits(bh_modbus_client_t *client,
                                              uint8_t unit_id,
                                              uint8_t fc,
                                              uint16_t start_addr,
                                              uint16_t quantity,
                                              uint8_t *out_bits,
                                              size_t out_bytes_cap) {
    if (!client || !out_bits) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    if (fc != BH_MODBUS_FC_READ_COILS && fc != BH_MODBUS_FC_READ_DISCRETE_INPUTS) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    if (quantity < 1u || quantity > BH_MODBUS_MAX_COILS_READ) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    const size_t expected_bytes = ((size_t)quantity + 7u) / 8u;
    if (out_bytes_cap < expected_bytes) {
        return BH_MODBUS_ERR_BUFFER_TOO_SMALL;
    }

    bh_modbus_pdu_t req = {0};
    bh_modbus_pdu_t resp = {0};
    req.fc = fc;
    bh_modbus_put_be16(req.data + 0u, start_addr);
    bh_modbus_put_be16(req.data + 2u, quantity);
    req.data_len = 4u;

    const bh_modbus_status_t st = client_exchange(client, unit_id, &req, &resp);
    if (st != BH_MODBUS_OK) {
        return st;
    }
    if (resp.data_len != 1u + expected_bytes || resp.data[0] != expected_bytes) {
        return BH_MODBUS_ERR_BAD_LENGTH;
    }
    for (size_t i = 0; i < expected_bytes; i++) {
        out_bits[i] = resp.data[1u + i];
    }
    return BH_MODBUS_OK;
}
