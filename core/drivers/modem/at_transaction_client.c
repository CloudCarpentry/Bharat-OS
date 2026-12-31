#include "at_transaction_client.h"

#include <stddef.h>

static void clear_bytes(void *dst, uint16_t len) {
    uint8_t *p = (uint8_t *)dst;
    for (uint16_t i = 0U; i < len; ++i) {
        p[i] = 0U;
    }
}

static int bounded_length(const char *s, uint16_t max_chars, uint16_t *out) {
    for (uint16_t i = 0U; i < max_chars; ++i) {
        if (s[i] == '\0') {
            *out = i;
            return 1;
        }
    }
    if (s[max_chars] != '\0') {
        return 0;
    }
    *out = max_chars;
    return 1;
}

static int is_printable_ascii(const char *s, uint16_t len) {
    for (uint16_t i = 0U; i < len; ++i) {
        unsigned char ch = (unsigned char)s[i];
        if (ch < 0x20U || ch > 0x7EU) {
            return 0;
        }
    }
    return 1;
}

static int time_reached(uint64_t now_ms, uint64_t deadline_ms) {
    return ((int64_t)(now_ms - deadline_ms) >= 0) ? 1 : 0;
}

static int elapsed_at_least(uint64_t now_ms, uint64_t since_ms, uint32_t ms) {
    return ((int64_t)(now_ms - since_ms) >= (int64_t)ms) ? 1 : 0;
}

static int line_matches_echo(const bh_at_tx_client_t *client,
                             const bh_at_event_t *evt) {
    uint16_t cmd_len = (uint16_t)(client->command_len - 1U);
    if (evt->line_len != cmd_len) {
        return 0;
    }
    for (uint16_t i = 0U; i < cmd_len; ++i) {
        if (evt->line[i] != client->command[i]) {
            return 0;
        }
    }
    return 1;
}

static int line_starts_with(const char *line, uint16_t line_len,
                            const char *prefix, uint16_t prefix_len) {
    if (prefix_len == 0U || line_len < prefix_len) {
        return 0;
    }
    for (uint16_t i = 0U; i < prefix_len; ++i) {
        if (line[i] != prefix[i]) {
            return 0;
        }
    }
    return 1;
}

static int prefix_length(const bh_at_tx_client_t *client, uint16_t *out) {
    if (client->solicited_prefix[0] == '\0') {
        *out = 0U;
        return 1;
    }
    return bounded_length(client->solicited_prefix,
                          (uint16_t)(BH_AT_PREFIX_MAX - 1U), out);
}

static int append_response_line(bh_at_tx_client_t *client,
                                const char *line,
                                uint16_t line_len) {
    uint32_t extra = (uint32_t)line_len + ((client->response_len > 0U) ? 1U : 0U);
    if ((uint32_t)client->response_len + extra >= (uint32_t)BH_AT_RESPONSE_MAX) {
        return 0;
    }
    if (client->response_len > 0U) {
        client->response[client->response_len] = '\n';
        client->response_len++;
    }
    for (uint16_t i = 0U; i < line_len; ++i) {
        client->response[client->response_len] = line[i];
        client->response_len++;
    }
    client->response[client->response_len] = '\0';
    return 1;
}

static bh_at_tx_status_t fail_transaction(bh_at_tx_client_t *client,
                                          bh_at_tx_result_t result,
                                          bh_at_tx_status_t status) {
    client->result = (uint8_t)result;
    client->state = (uint8_t)BH_AT_TX_STATE_NEEDS_RESYNC;
    bh_at_parser_reset(&client->parser);
    return status;
}

/*
 * Handles one classified parser event. Returns 1 if the response buffer is
 * full, or 0 otherwise.
 */
static int handle_event(bh_at_tx_client_t *client, const bh_at_event_t *evt) {
    uint16_t pfx_len = 0U;
    (void)prefix_length(client, &pfx_len);

    if (client->state == (uint8_t)BH_AT_TX_STATE_DONE) {
        /* Only keep collecting URCs that arrive after the final code. */
        if (evt->kind == BH_AT_EVENT_URC &&
            !line_starts_with(evt->line, evt->line_len,
                              client->solicited_prefix, pfx_len)) {
            client->urc_count++;
            if (client->on_urc) {
                client->on_urc(client->urc_ctx, evt->line, evt->line_len);
            }
        }
        return 0;
    }

    switch (evt->kind) {
    case BH_AT_EVENT_FINAL_OK:
        client->result = (uint8_t)BH_AT_TX_RESULT_OK;
        client->state = (uint8_t)BH_AT_TX_STATE_DONE;
        return 0;
    case BH_AT_EVENT_FINAL_ERROR:
        client->result = (uint8_t)BH_AT_TX_RESULT_ERROR;
        client->state = (uint8_t)BH_AT_TX_STATE_DONE;
        return 0;
    case BH_AT_EVENT_FINAL_CME_ERROR:
        client->result = (uint8_t)BH_AT_TX_RESULT_CME_ERROR;
        client->error_code = (uint32_t)evt->error_code;
        client->state = (uint8_t)BH_AT_TX_STATE_DONE;
        return 0;
    case BH_AT_EVENT_FINAL_CMS_ERROR:
        client->result = (uint8_t)BH_AT_TX_RESULT_CMS_ERROR;
        client->error_code = (uint32_t)evt->error_code;
        client->state = (uint8_t)BH_AT_TX_STATE_DONE;
        return 0;
    default:
        break;
    }

    if (line_matches_echo(client, evt)) {
        client->echo_count++;
        return 0;
    }

    if (line_starts_with(evt->line, evt->line_len,
                         client->solicited_prefix, pfx_len)) {
        return append_response_line(client, evt->line, evt->line_len) ? 0 : 1;
    }

    if (evt->kind == BH_AT_EVENT_URC) {
        client->urc_count++;
        if (client->on_urc) {
            client->on_urc(client->urc_ctx, evt->line, evt->line_len);
        }
        return 0;
    }

    if (evt->kind == BH_AT_EVENT_INFO) {
        return append_response_line(client, evt->line, evt->line_len) ? 0 : 1;
    }

    return 0;
}

void bh_at_tx_init(bh_at_tx_client_t *client,
                   const bh_at_tx_ops_t *ops,
                   void *io_ctx,
                   bh_at_tx_urc_fn on_urc,
                   void *urc_ctx) {
    if (!client) {
        return;
    }
    clear_bytes(client, (uint16_t)sizeof(*client));
    bh_at_parser_init(&client->parser);
    client->ops = ops;
    client->io_ctx = io_ctx;
    client->on_urc = on_urc;
    client->urc_ctx = urc_ctx;
    client->state = (uint8_t)BH_AT_TX_STATE_IDLE;
    client->result = (uint8_t)BH_AT_TX_RESULT_NONE;
    client->error_code = (uint32_t)BH_AT_ERROR_CODE_UNKNOWN;
}

bh_at_tx_status_t bh_at_tx_start(bh_at_tx_client_t *client,
                                 const char *command,
                                 const char *solicited_prefix,
                                 uint32_t timeout_ms,
                                 uint64_t now_ms) {
    if (!client || !command || timeout_ms == 0U) {
        return BH_AT_TX_STATUS_INVALID_ARG;
    }
    if (!client->ops || !client->ops->write || !client->ops->read) {
        return BH_AT_TX_STATUS_INVALID_ARG;
    }
    if (client->state != (uint8_t)BH_AT_TX_STATE_IDLE &&
        client->state != (uint8_t)BH_AT_TX_STATE_DONE) {
        return BH_AT_TX_STATUS_BUSY;
    }

    uint16_t cmd_len = 0U;
    if (!bounded_length(command, (uint16_t)(BH_AT_CMD_MAX - 2U), &cmd_len) ||
        cmd_len == 0U || !is_printable_ascii(command, cmd_len)) {
        return BH_AT_TX_STATUS_INVALID_ARG;
    }

    uint16_t pfx_len = 0U;
    if (solicited_prefix && solicited_prefix[0] != '\0') {
        if (!bounded_length(solicited_prefix,
                            (uint16_t)(BH_AT_PREFIX_MAX - 1U), &pfx_len) ||
            !is_printable_ascii(solicited_prefix, pfx_len)) {
            return BH_AT_TX_STATUS_INVALID_ARG;
        }
    }

    bh_at_parser_reset(&client->parser);
    clear_bytes(client->command, (uint16_t)sizeof(client->command));
    clear_bytes(client->response, (uint16_t)sizeof(client->response));
    clear_bytes(client->solicited_prefix, (uint16_t)sizeof(client->solicited_prefix));

    for (uint16_t i = 0U; i < cmd_len; ++i) {
        client->command[i] = command[i];
    }
    client->command[cmd_len] = '\r';
    client->command[cmd_len + 1U] = '\0';
    client->command_len = (uint16_t)(cmd_len + 1U);

    if (pfx_len > 0U) {
        for (uint16_t i = 0U; i < pfx_len; ++i) {
            client->solicited_prefix[i] = solicited_prefix[i];
        }
        client->solicited_prefix[pfx_len] = '\0';
    }

    client->tx_offset = 0U;
    client->response_len = 0U;
    client->urc_count = 0U;
    client->echo_count = 0U;
    client->error_code = (uint32_t)BH_AT_ERROR_CODE_UNKNOWN;
    client->deadline_ms = now_ms + (uint64_t)timeout_ms;
    client->result = (uint8_t)BH_AT_TX_RESULT_NONE;
    client->state = (uint8_t)BH_AT_TX_STATE_SENDING;
    return BH_AT_TX_STATUS_OK;
}

bh_at_tx_status_t bh_at_tx_poll(bh_at_tx_client_t *client, uint64_t now_ms) {
    if (!client || !client->ops || !client->ops->write || !client->ops->read) {
        return BH_AT_TX_STATUS_INVALID_ARG;
    }
    if (client->state == (uint8_t)BH_AT_TX_STATE_DONE) {
        /* The transaction is complete, but keep delivering late URCs. */
        uint8_t tail[BH_AT_TX_FRAGMENT_MAX];
        int32_t got = client->ops->read(client->io_ctx, tail,
                                        (uint16_t)sizeof(tail));
        if (got < 0 || got > (int32_t)sizeof(tail)) {
            return fail_transaction(client, BH_AT_TX_RESULT_IO_ERROR,
                                    BH_AT_TX_STATUS_IO);
        }
        for (int32_t i = 0; i < got; ++i) {
            bh_at_event_t evt;
            bh_at_status_t pst = bh_at_parser_feed(&client->parser,
                                                   tail[i], &evt);
            if (pst != BH_AT_OK) {
                /* The parser discards the rest of the rejected line itself. */
                continue;
            }
            if (pst == BH_AT_OK && evt.kind != BH_AT_EVENT_NONE) {
                (void)handle_event(client, &evt);
            }
        }
        return BH_AT_TX_STATUS_OK;
    }
    if (client->state == (uint8_t)BH_AT_TX_STATE_IDLE) {
        return BH_AT_TX_STATUS_INVALID_ARG;
    }
    if (client->state == (uint8_t)BH_AT_TX_STATE_NEEDS_RESYNC ||
        client->state == (uint8_t)BH_AT_TX_STATE_RESYNCING) {
        return BH_AT_TX_STATUS_BUSY;
    }
    if (time_reached(now_ms, client->deadline_ms)) {
        return fail_transaction(client, BH_AT_TX_RESULT_TIMEOUT,
                                BH_AT_TX_STATUS_TIMEOUT);
    }

    if (client->state == (uint8_t)BH_AT_TX_STATE_SENDING) {
        uint16_t remaining = (uint16_t)(client->command_len - client->tx_offset);
        uint16_t chunk = (remaining < BH_AT_TX_FRAGMENT_MAX)
                             ? remaining
                             : (uint16_t)BH_AT_TX_FRAGMENT_MAX;
        int32_t written = client->ops->write(
            client->io_ctx,
            (const uint8_t *)&client->command[client->tx_offset],
            chunk);
        if (written < 0 || written > (int32_t)chunk) {
            return fail_transaction(client, BH_AT_TX_RESULT_IO_ERROR,
                                    BH_AT_TX_STATUS_IO);
        }
        client->tx_offset = (uint16_t)(client->tx_offset + (uint16_t)written);
        if (client->tx_offset >= client->command_len) {
            client->state = (uint8_t)BH_AT_TX_STATE_WAITING;
        }
    }

    uint8_t rx[BH_AT_TX_FRAGMENT_MAX];
    int32_t got = client->ops->read(client->io_ctx, rx, (uint16_t)sizeof(rx));
    if (got < 0 || got > (int32_t)sizeof(rx)) {
        return fail_transaction(client, BH_AT_TX_RESULT_IO_ERROR,
                                BH_AT_TX_STATUS_IO);
    }

    for (int32_t i = 0; i < got; ++i) {
        bh_at_event_t evt;
        bh_at_status_t pst = bh_at_parser_feed(&client->parser, rx[i], &evt);
        if (pst == BH_AT_ERR_OVERFLOW) {
            return fail_transaction(client, BH_AT_TX_RESULT_OVERFLOW,
                                    BH_AT_TX_STATUS_OVERFLOW);
        }
        if (pst == BH_AT_ERR_MALFORMED) {
            return fail_transaction(client, BH_AT_TX_RESULT_MALFORMED,
                                    BH_AT_TX_STATUS_MALFORMED);
        }
        if (pst != BH_AT_OK) {
            return fail_transaction(client, BH_AT_TX_RESULT_IO_ERROR,
                                    BH_AT_TX_STATUS_INVALID_ARG);
        }
        if (evt.kind == BH_AT_EVENT_NONE) {
            continue;
        }
        if (handle_event(client, &evt) != 0) {
            return fail_transaction(client, BH_AT_TX_RESULT_RESPONSE_OVERFLOW,
                                    BH_AT_TX_STATUS_RESPONSE_OVERFLOW);
        }
    }

    return BH_AT_TX_STATUS_OK;
}

bh_at_tx_status_t bh_at_tx_cancel(bh_at_tx_client_t *client) {
    if (!client) {
        return BH_AT_TX_STATUS_INVALID_ARG;
    }
    if (client->state == (uint8_t)BH_AT_TX_STATE_SENDING ||
        client->state == (uint8_t)BH_AT_TX_STATE_WAITING) {
        client->result = (uint8_t)BH_AT_TX_RESULT_CANCELLED;
        client->state = (uint8_t)BH_AT_TX_STATE_NEEDS_RESYNC;
        bh_at_parser_reset(&client->parser);
        return BH_AT_TX_STATUS_OK;
    }
    if (client->state == (uint8_t)BH_AT_TX_STATE_NEEDS_RESYNC ||
        client->state == (uint8_t)BH_AT_TX_STATE_RESYNCING) {
        return BH_AT_TX_STATUS_OK;
    }
    return BH_AT_TX_STATUS_INVALID_ARG;
}

bh_at_tx_status_t bh_at_tx_resync(bh_at_tx_client_t *client,
                                  uint64_t now_ms,
                                  uint32_t quiet_ms) {
    if (!client || !client->ops || !client->ops->read || quiet_ms == 0U) {
        return BH_AT_TX_STATUS_INVALID_ARG;
    }
    if (client->state == (uint8_t)BH_AT_TX_STATE_NEEDS_RESYNC) {
        client->state = (uint8_t)BH_AT_TX_STATE_RESYNCING;
        client->resync_quiet_ms = quiet_ms;
        client->resync_last_ms = now_ms;
        bh_at_parser_reset(&client->parser);
    } else if (client->state == (uint8_t)BH_AT_TX_STATE_RESYNCING) {
        if (quiet_ms != client->resync_quiet_ms) {
            return BH_AT_TX_STATUS_INVALID_ARG;
        }
    } else {
        return BH_AT_TX_STATUS_INVALID_ARG;
    }

    uint8_t discard[BH_AT_TX_FRAGMENT_MAX];
    int32_t got = client->ops->read(client->io_ctx, discard,
                                    (uint16_t)sizeof(discard));
    if (got < 0 || got > (int32_t)sizeof(discard)) {
        return BH_AT_TX_STATUS_IO;
    }
    if (got > 0) {
        client->resync_last_ms = now_ms;
        return BH_AT_TX_STATUS_BUSY;
    }
    if (!elapsed_at_least(now_ms, client->resync_last_ms,
                          client->resync_quiet_ms)) {
        return BH_AT_TX_STATUS_BUSY;
    }

    bh_at_parser_reset(&client->parser);
    client->state = (uint8_t)BH_AT_TX_STATE_IDLE;
    client->result = (uint8_t)BH_AT_TX_RESULT_NONE;
    client->error_code = (uint32_t)BH_AT_ERROR_CODE_UNKNOWN;
    return BH_AT_TX_STATUS_OK;
}

bh_at_tx_state_t bh_at_tx_state(const bh_at_tx_client_t *client) {
    if (!client) {
        return BH_AT_TX_STATE_IDLE;
    }
    return (bh_at_tx_state_t)client->state;
}

bh_at_tx_result_t bh_at_tx_result(const bh_at_tx_client_t *client) {
    if (!client) {
        return BH_AT_TX_RESULT_NONE;
    }
    return (bh_at_tx_result_t)client->result;
}

uint32_t bh_at_tx_error_code(const bh_at_tx_client_t *client) {
    if (!client) {
        return (uint32_t)BH_AT_ERROR_CODE_UNKNOWN;
    }
    return client->error_code;
}

uint16_t bh_at_tx_urc_count(const bh_at_tx_client_t *client) {
    if (!client) {
        return 0U;
    }
    return client->urc_count;
}

uint16_t bh_at_tx_echo_count(const bh_at_tx_client_t *client) {
    if (!client) {
        return 0U;
    }
    return client->echo_count;
}

const char *bh_at_tx_response(const bh_at_tx_client_t *client, uint16_t *len) {
    if (!client) {
        if (len) {
            *len = 0U;
        }
        return NULL;
    }
    if (len) {
        *len = client->response_len;
    }
    return client->response;
}
