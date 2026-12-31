#include "modem_status_monitor.h"

#include <stddef.h>

enum {
    STEP_SIM = 0,
    STEP_REG = 1,
    STEP_OPERATOR = 2,
    STEP_SIGNAL = 3,
    STEP_COUNT = 4,
    STEP_NONE = 0xFF
};

typedef struct step_command {
    const char *command;
    const char *prefix;
} step_command_t;

static const step_command_t g_commands[STEP_COUNT] = {
    {"AT+CPIN?", "+CPIN:"},
    {"AT+CREG?", "+CREG:"},
    {"AT+COPS?", "+COPS:"},
    {"AT+CSQ", "+CSQ:"}
};

#define MAX_FIELDS 6U

typedef struct field_span {
    const char *p;
    uint16_t len;
    uint8_t quoted;
} field_span_t;

static void clear_bytes(void *dst, uint16_t len) {
    uint8_t *p = (uint8_t *)dst;
    for (uint16_t i = 0U; i < len; ++i) {
        p[i] = 0U;
    }
}

static uint16_t text_len(const char *s) {
    uint16_t n = 0U;
    while (s[n] != '\0') {
        n++;
    }
    return n;
}

static int span_eq(const char *p, uint16_t len, const char *lit) {
    uint16_t lit_len = text_len(lit);
    if (len != lit_len) {
        return 0;
    }
    for (uint16_t i = 0U; i < len; ++i) {
        if (p[i] != lit[i]) {
            return 0;
        }
    }
    return 1;
}

static int span_contains(const char *p, uint16_t len, const char *needle) {
    uint16_t nlen = text_len(needle);
    if (nlen == 0U || len < nlen) {
        return 0;
    }
    for (uint16_t i = 0U; i + nlen <= len; ++i) {
        uint16_t j = 0U;
        while (j < nlen && p[i + j] == needle[j]) {
            j++;
        }
        if (j == nlen) {
            return 1;
        }
    }
    return 0;
}

static void trim_span(const char **p, uint16_t *len) {
    while (*len > 0U && **p == ' ') {
        (*p)++;
        (*len)--;
    }
    while (*len > 0U && (*p)[*len - 1U] == ' ') {
        (*len)--;
    }
}

static int line_after_prefix(const char *line, const char *prefix,
                             const char **rest) {
    const char *p = line;
    const char *q = prefix;
    while (*q != '\0') {
        if (*p != *q) {
            return 0;
        }
        p++;
        q++;
    }
    *rest = p;
    return 1;
}

static int parse_fields(const char *s, field_span_t *fields,
                        uint8_t max_fields, uint8_t *out_count) {
    uint8_t count = 0U;
    while (*s == ' ') {
        s++;
    }
    if (*s == '\0') {
        return 0;
    }
    for (;;) {
        if (count >= max_fields) {
            return 0;
        }
        field_span_t *f = &fields[count];
        if (*s == '"') {
            f->quoted = 1U;
            s++;
            f->p = s;
            while (*s != '\0' && *s != '"') {
                s++;
            }
            if (*s != '"') {
                return 0;
            }
            f->len = (uint16_t)(s - f->p);
            s++;
        } else {
            f->quoted = 0U;
            f->p = s;
            while (*s != '\0' && *s != ',') {
                s++;
            }
            f->len = (uint16_t)(s - f->p);
            trim_span(&f->p, &f->len);
        }
        count++;
        while (*s == ' ') {
            s++;
        }
        if (*s == '\0') {
            break;
        }
        if (*s != ',') {
            return 0;
        }
        s++;
        if (*s == '\0') {
            return 0;
        }
    }
    *out_count = count;
    return 1;
}

static int parse_u32(const field_span_t *f, uint32_t *out) {
    if (f->len == 0U || f->len > 6U) {
        return 0;
    }
    uint32_t v = 0U;
    for (uint16_t i = 0U; i < f->len; ++i) {
        char c = f->p[i];
        if (c < '0' || c > '9') {
            return 0;
        }
        v = (v * 10U) + (uint32_t)(c - '0');
    }
    *out = v;
    return 1;
}

static void snapshot_clear(bh_modem_status_snapshot_t *s, uint32_t keep_urc) {
    clear_bytes(s, (uint16_t)sizeof(*s));
    s->sim_state = BH_SIM_STATE_ABSENT;
    s->reg_state = BH_REG_STATE_NOT_REGISTERED;
    s->rat = BH_RAT_NONE;
    s->rssi_dbm = BH_MODEM_STATUS_UNKNOWN_DBM;
    s->ber = BH_MODEM_STATUS_UNKNOWN_BER;
    s->urc_updates = keep_urc;
}

static void notify_update(bh_modem_status_monitor_t *m) {
    if (m->on_update) {
        m->on_update(m->update_ctx, &m->snapshot);
    }
}

static void set_sim_state(bh_modem_status_monitor_t *m, bh_sim_state_t state) {
    m->snapshot.sim_state = state;
    m->snapshot.valid_mask |= (uint8_t)BH_MODEM_STATUS_VALID_SIM;
}

static int map_reg_state(uint32_t stat, bh_reg_state_t *out) {
    switch (stat) {
        case 0U:
        case 4U:
            *out = BH_REG_STATE_NOT_REGISTERED;
            return 1;
        case 1U:
            *out = BH_REG_STATE_HOME;
            return 1;
        case 2U:
            *out = BH_REG_STATE_SEARCHING;
            return 1;
        case 3U:
            *out = BH_REG_STATE_DENIED;
            return 1;
        case 5U:
            *out = BH_REG_STATE_ROAMING;
            return 1;
        default:
            return 0;
    }
}

static int map_act(uint32_t act, bh_rat_t *out) {
    switch (act) {
        case 0U:
        case 1U:
        case 3U:
            *out = BH_RAT_GSM;
            return 1;
        case 2U:
        case 4U:
        case 5U:
        case 6U:
            *out = BH_RAT_UMTS;
            return 1;
        case 7U:
            *out = BH_RAT_LTE;
            return 1;
        case 11U:
            *out = BH_RAT_NR_5G;
            return 1;
        default:
            return 0;
    }
}

static int parse_act_field(bh_modem_status_monitor_t *m, const field_span_t *f) {
    uint32_t act = 0U;
    bh_rat_t rat = BH_RAT_NONE;
    if (!parse_u32(f, &act) || !map_act(act, &rat)) {
        return 0;
    }
    m->snapshot.rat = rat;
    return 1;
}

static int parse_cpin_value(const char *p, uint16_t len, bh_sim_state_t *out) {
    trim_span(&p, &len);
    if (span_eq(p, len, "READY")) {
        *out = BH_SIM_STATE_READY;
        return 1;
    }
    if (span_eq(p, len, "NOT INSERTED")) {
        *out = BH_SIM_STATE_ABSENT;
        return 1;
    }
    if (span_eq(p, len, "NOT READY")) {
        *out = BH_SIM_STATE_INSERTED;
        return 1;
    }
    if (span_contains(p, len, "PUK")) {
        *out = BH_SIM_STATE_PUK_REQUIRED;
        return 1;
    }
    if (span_contains(p, len, "PIN")) {
        *out = BH_SIM_STATE_PIN_REQUIRED;
        return 1;
    }
    return 0;
}

static int map_cme_sim(uint32_t code, bh_sim_state_t *out) {
    switch (code) {
        case 10U: /* SIM not inserted */
            *out = BH_SIM_STATE_ABSENT;
            return 1;
        case 11U: /* SIM PIN required */
            *out = BH_SIM_STATE_PIN_REQUIRED;
            return 1;
        case 12U: /* SIM PUK required */
            *out = BH_SIM_STATE_PUK_REQUIRED;
            return 1;
        case 13U: /* SIM failure */
        case 15U: /* SIM wrong */
            *out = BH_SIM_STATE_ERROR;
            return 1;
        default:
            return 0;
    }
}

static int parse_cpin_line(bh_modem_status_monitor_t *m, const char *line) {
    const char *rest = NULL;
    if (!line_after_prefix(line, "+CPIN:", &rest)) {
        return 0;
    }
    bh_sim_state_t state = BH_SIM_STATE_ERROR;
    if (!parse_cpin_value(rest, text_len(rest), &state)) {
        return 0;
    }
    set_sim_state(m, state);
    return 1;
}

static int parse_reg_line(bh_modem_status_monitor_t *m, const char *line,
                          const char *prefix, int query_form) {
    const char *rest = NULL;
    if (!line_after_prefix(line, prefix, &rest)) {
        return 0;
    }
    field_span_t fields[MAX_FIELDS];
    uint8_t count = 0U;
    if (!parse_fields(rest, fields, (uint8_t)MAX_FIELDS, &count)) {
        return 0;
    }

    uint8_t stat_idx = 0U;
    uint8_t act_idx = 0U;
    uint8_t has_act = 0U;
    if (query_form) {
        if (count < 2U) {
            return 0;
        }
        uint32_t n = 0U;
        if (!parse_u32(&fields[0], &n) || n > 2U) {
            return 0;
        }
        stat_idx = 1U;
        if (count >= 5U) {
            act_idx = 4U;
            has_act = 1U;
        }
    } else {
        if (count < 1U) {
            return 0;
        }
        if (count >= 4U) {
            act_idx = 3U;
            has_act = 1U;
        }
    }

    uint32_t stat = 0U;
    bh_reg_state_t reg = BH_REG_STATE_NOT_REGISTERED;
    if (!parse_u32(&fields[stat_idx], &stat) || !map_reg_state(stat, &reg)) {
        return 0;
    }
    m->snapshot.reg_state = reg;
    m->snapshot.valid_mask |= (uint8_t)BH_MODEM_STATUS_VALID_REG;
    if (has_act) {
        (void)parse_act_field(m, &fields[act_idx]);
    }
    return 1;
}

static int parse_cops_line(bh_modem_status_monitor_t *m, const char *line) {
    const char *rest = NULL;
    if (!line_after_prefix(line, "+COPS:", &rest)) {
        return 0;
    }
    field_span_t fields[MAX_FIELDS];
    uint8_t count = 0U;
    if (!parse_fields(rest, fields, (uint8_t)MAX_FIELDS, &count)) {
        return 0;
    }

    if (count == 1U) {
        uint32_t mode = 0U;
        if (!parse_u32(&fields[0], &mode) || mode != 0U) {
            return 0;
        }
        clear_bytes(m->snapshot.operator_name,
                    (uint16_t)sizeof(m->snapshot.operator_name));
        m->snapshot.mcc = 0U;
        m->snapshot.mnc = 0U;
        m->snapshot.valid_mask |= (uint8_t)BH_MODEM_STATUS_VALID_OPERATOR;
        return 1;
    }
    if (count < 3U) {
        return 0;
    }

    uint32_t format = 0U;
    if (!parse_u32(&fields[1], &format)) {
        return 0;
    }
    if (format == 2U) {
        const field_span_t *op = &fields[2];
        if ((op->len != 5U && op->len != 6U)) {
            return 0;
        }
        uint32_t mcc = 0U;
        for (uint16_t i = 0U; i < 3U; ++i) {
            if (op->p[i] < '0' || op->p[i] > '9') {
                return 0;
            }
            mcc = (mcc * 10U) + (uint32_t)(op->p[i] - '0');
        }
        uint32_t mnc = 0U;
        for (uint16_t i = 3U; i < op->len; ++i) {
            if (op->p[i] < '0' || op->p[i] > '9') {
                return 0;
            }
            mnc = (mnc * 10U) + (uint32_t)(op->p[i] - '0');
        }
        clear_bytes(m->snapshot.operator_name,
                    (uint16_t)sizeof(m->snapshot.operator_name));
        m->snapshot.mcc = (uint16_t)mcc;
        m->snapshot.mnc = (uint16_t)mnc;
    } else if (format == 0U || format == 1U) {
        const field_span_t *op = &fields[2];
        uint16_t cap = (uint16_t)(BH_TEL_MAX_OP_LEN - 1U);
        uint16_t n = (op->len < cap) ? op->len : cap;
        for (uint16_t i = 0U; i < n; ++i) {
            m->snapshot.operator_name[i] = op->p[i];
        }
        m->snapshot.operator_name[n] = '\0';
        m->snapshot.mcc = 0U;
        m->snapshot.mnc = 0U;
    } else {
        return 0;
    }

    if (count >= 4U) {
        (void)parse_act_field(m, &fields[3]);
    }
    m->snapshot.valid_mask |= (uint8_t)BH_MODEM_STATUS_VALID_OPERATOR;
    return 1;
}

static int parse_csq_line(bh_modem_status_monitor_t *m, const char *line) {
    const char *rest = NULL;
    if (!line_after_prefix(line, "+CSQ:", &rest)) {
        return 0;
    }
    field_span_t fields[MAX_FIELDS];
    uint8_t count = 0U;
    if (!parse_fields(rest, fields, (uint8_t)MAX_FIELDS, &count) || count != 2U) {
        return 0;
    }
    uint32_t rssi = 0U;
    uint32_t ber = 0U;
    if (!parse_u32(&fields[0], &rssi) || !parse_u32(&fields[1], &ber)) {
        return 0;
    }
    if (ber > 7U && ber != 99U) {
        return 0;
    }

    if (rssi <= 31U) {
        m->snapshot.rssi_dbm = -113 + (int32_t)(rssi * 2U);
        if (rssi == 0U) {
            m->snapshot.signal_bars = 0U;
        } else if (rssi < 10U) {
            m->snapshot.signal_bars = 1U;
        } else if (rssi < 15U) {
            m->snapshot.signal_bars = 2U;
        } else if (rssi < 20U) {
            m->snapshot.signal_bars = 3U;
        } else {
            m->snapshot.signal_bars = 4U;
        }
    } else if (rssi == 99U) {
        m->snapshot.rssi_dbm = BH_MODEM_STATUS_UNKNOWN_DBM;
        m->snapshot.signal_bars = 0U;
    } else {
        return 0;
    }
    m->snapshot.ber = (uint8_t)ber;
    m->snapshot.valid_mask |= (uint8_t)BH_MODEM_STATUS_VALID_SIGNAL;
    return 1;
}

static void monitor_urc_cb(void *ctx, const char *line, uint16_t line_len) {
    (void)line_len;
    bh_modem_status_monitor_t *m = (bh_modem_status_monitor_t *)ctx;
    if (!m || !line) {
        return;
    }
    int updated = 0;
    const char *rest = NULL;
    if (line_after_prefix(line, "+CPIN:", &rest)) {
        updated = parse_cpin_line(m, line);
    } else if (line_after_prefix(line, "+CREG:", &rest)) {
        updated = parse_reg_line(m, line, "+CREG:", 0);
    } else if (line_after_prefix(line, "+CGREG:", &rest)) {
        updated = parse_reg_line(m, line, "+CGREG:", 0);
    } else if (line_after_prefix(line, "+CEREG:", &rest)) {
        updated = parse_reg_line(m, line, "+CEREG:", 0);
    } else if (line_after_prefix(line, "+COPS:", &rest)) {
        updated = parse_cops_line(m, line);
    } else if (line_after_prefix(line, "+CSQ:", &rest)) {
        updated = parse_csq_line(m, line);
    }

    if (updated) {
        m->snapshot.urc_updates++;
        notify_update(m);
    }
}

static int parse_response_for_step(bh_modem_status_monitor_t *m, uint8_t step,
                                   const char *line) {
    switch (step) {
        case STEP_SIM:
            return parse_cpin_line(m, line);
        case STEP_REG:
            return parse_reg_line(m, line, "+CREG:", 1);
        case STEP_OPERATOR:
            return parse_cops_line(m, line);
        case STEP_SIGNAL:
            return parse_csq_line(m, line);
        default:
            return 0;
    }
}

static int parse_step_response(bh_modem_status_monitor_t *m, uint8_t step) {
    uint16_t resp_len = 0U;
    const char *resp = bh_at_tx_response(&m->tx, &resp_len);
    if (!resp || resp_len == 0U) {
        return 0;
    }
    char line[BH_AT_LINE_MAX];
    uint16_t pos = 0U;
    while (pos <= resp_len) {
        uint16_t end = pos;
        while (end < resp_len && resp[end] != '\n') {
            end++;
        }
        uint16_t line_len = (uint16_t)(end - pos);
        if (line_len > 0U && line_len < BH_AT_LINE_MAX) {
            for (uint16_t i = 0U; i < line_len; ++i) {
                line[i] = resp[pos + i];
            }
            line[line_len] = '\0';
            if (parse_response_for_step(m, step, line)) {
                return 1;
            }
        }
        if (end >= resp_len) {
            break;
        }
        pos = (uint16_t)(end + 1U);
    }
    return 0;
}

static void mark_failed(bh_modem_status_monitor_t *m, uint8_t step,
                        uint32_t error_code) {
    m->failed_mask |= (uint8_t)(1U << step);
    m->last_error_step = step;
    m->last_error_code = error_code;
}

static void complete_step(bh_modem_status_monitor_t *m) {
    bh_at_tx_result_t res = bh_at_tx_result(&m->tx);
    uint32_t error_code = bh_at_tx_error_code(&m->tx);
    int ok = 0;
    if (res == BH_AT_TX_RESULT_OK) {
        ok = parse_step_response(m, m->step);
    } else if (res == BH_AT_TX_RESULT_CME_ERROR && m->step == STEP_SIM) {
        bh_sim_state_t state = BH_SIM_STATE_ERROR;
        if (map_cme_sim(error_code, &state)) {
            set_sim_state(m, state);
            ok = 1;
        }
    }
    if (!ok) {
        mark_failed(m, m->step, error_code);
    }
}

static bh_modem_status_result_t map_tx_failure(bh_at_tx_result_t res) {
    switch (res) {
        case BH_AT_TX_RESULT_TIMEOUT:
            return BH_MODEM_STATUS_RESULT_TIMEOUT;
        case BH_AT_TX_RESULT_CANCELLED:
            return BH_MODEM_STATUS_RESULT_CANCELLED;
        case BH_AT_TX_RESULT_OVERFLOW:
            return BH_MODEM_STATUS_RESULT_OVERFLOW;
        case BH_AT_TX_RESULT_MALFORMED:
            return BH_MODEM_STATUS_RESULT_MALFORMED;
        case BH_AT_TX_RESULT_RESPONSE_OVERFLOW:
            return BH_MODEM_STATUS_RESULT_RESPONSE_OVERFLOW;
        case BH_AT_TX_RESULT_IO_ERROR:
            return BH_MODEM_STATUS_RESULT_IO_ERROR;
        default:
            return BH_MODEM_STATUS_RESULT_MALFORMED;
    }
}

static bh_at_tx_status_t advance_after_step(bh_modem_status_monitor_t *m,
                                            uint64_t now_ms) {
    if ((uint8_t)(m->step + 1U) < (uint8_t)STEP_COUNT) {
        m->step = (uint8_t)(m->step + 1U);
        bh_at_tx_status_t st = bh_at_tx_start(&m->tx,
                                              g_commands[m->step].command,
                                              g_commands[m->step].prefix,
                                              m->config.command_timeout_ms,
                                              now_ms);
        if (st != BH_AT_TX_STATUS_OK) {
            m->failed_mask |= (uint8_t)(1U << m->step);
            m->last_error_step = m->step;
            m->last_error_code = (uint32_t)BH_AT_ERROR_CODE_UNKNOWN;
            m->result = (uint8_t)BH_MODEM_STATUS_RESULT_MALFORMED;
            m->state = (uint8_t)BH_MODEM_STATUS_STATE_NEEDS_RESYNC;
            return st;
        }
        m->state = (uint8_t)BH_MODEM_STATUS_STATE_ACTIVE;
        return BH_AT_TX_STATUS_OK;
    }

    m->state = (uint8_t)BH_MODEM_STATUS_STATE_COMPLETE;
    m->result = (uint8_t)((m->failed_mask == 0U)
                              ? BH_MODEM_STATUS_RESULT_OK
                              : BH_MODEM_STATUS_RESULT_PARTIAL);
    m->refresh_count++;
    notify_update(m);
    return BH_AT_TX_STATUS_OK;
}

bh_at_tx_status_t bh_modem_status_init(bh_modem_status_monitor_t *monitor,
                                       const bh_at_tx_ops_t *ops,
                                       void *io_ctx,
                                       const bh_modem_status_config_t *config,
                                       bh_modem_status_update_fn on_update,
                                       void *update_ctx) {
    if (!monitor) {
        return BH_AT_TX_STATUS_INVALID_ARG;
    }
    clear_bytes(monitor, (uint16_t)sizeof(*monitor));
    snapshot_clear(&monitor->snapshot, 0U);
    monitor->state = (uint8_t)BH_MODEM_STATUS_STATE_IDLE;
    monitor->result = (uint8_t)BH_MODEM_STATUS_RESULT_NONE;
    monitor->step = (uint8_t)STEP_NONE;
    monitor->last_error_step = (uint8_t)STEP_NONE;
    monitor->last_error_code = (uint32_t)BH_AT_ERROR_CODE_UNKNOWN;
    monitor->on_update = on_update;
    monitor->update_ctx = update_ctx;

    if (!ops || !ops->write || !ops->read || !config ||
        config->command_timeout_ms == 0U || config->resync_quiet_ms == 0U) {
        return BH_AT_TX_STATUS_INVALID_ARG;
    }
    monitor->config = *config;
    bh_at_tx_init(&monitor->tx, ops, io_ctx, monitor_urc_cb, monitor);
    return BH_AT_TX_STATUS_OK;
}

bh_at_tx_status_t bh_modem_status_refresh(bh_modem_status_monitor_t *monitor,
                                          uint64_t now_ms) {
    if (!monitor || !monitor->tx.ops) {
        return BH_AT_TX_STATUS_INVALID_ARG;
    }
    if (monitor->state != (uint8_t)BH_MODEM_STATUS_STATE_IDLE &&
        monitor->state != (uint8_t)BH_MODEM_STATUS_STATE_COMPLETE) {
        return BH_AT_TX_STATUS_BUSY;
    }

    uint32_t keep_urc = monitor->snapshot.urc_updates;
    snapshot_clear(&monitor->snapshot, keep_urc);
    monitor->failed_mask = 0U;
    monitor->last_error_step = (uint8_t)STEP_NONE;
    monitor->last_error_code = (uint32_t)BH_AT_ERROR_CODE_UNKNOWN;
    monitor->result = (uint8_t)BH_MODEM_STATUS_RESULT_NONE;
    monitor->step = (uint8_t)STEP_SIM;

    bh_at_tx_status_t st = bh_at_tx_start(&monitor->tx,
                                          g_commands[STEP_SIM].command,
                                          g_commands[STEP_SIM].prefix,
                                          monitor->config.command_timeout_ms,
                                          now_ms);
    if (st != BH_AT_TX_STATUS_OK) {
        return st;
    }
    monitor->state = (uint8_t)BH_MODEM_STATUS_STATE_ACTIVE;
    return BH_AT_TX_STATUS_OK;
}

bh_at_tx_status_t bh_modem_status_poll(bh_modem_status_monitor_t *monitor,
                                       uint64_t now_ms) {
    if (!monitor || !monitor->tx.ops) {
        return BH_AT_TX_STATUS_INVALID_ARG;
    }
    switch (monitor->state) {
        case BH_MODEM_STATUS_STATE_IDLE:
            return BH_AT_TX_STATUS_INVALID_ARG;
        case BH_MODEM_STATUS_STATE_NEEDS_RESYNC:
        case BH_MODEM_STATUS_STATE_RESYNCING:
            return BH_AT_TX_STATUS_BUSY;
        case BH_MODEM_STATUS_STATE_COMPLETE: {
            bh_at_tx_status_t st = bh_at_tx_poll(&monitor->tx, now_ms);
            if (st == BH_AT_TX_STATUS_OK || st == BH_AT_TX_STATUS_BUSY ||
                st == BH_AT_TX_STATUS_INVALID_ARG) {
                return st;
            }
            monitor->result = (uint8_t)map_tx_failure(bh_at_tx_result(&monitor->tx));
            monitor->last_error_step = monitor->step;
            monitor->last_error_code = bh_at_tx_error_code(&monitor->tx);
            monitor->state = (uint8_t)BH_MODEM_STATUS_STATE_NEEDS_RESYNC;
            return st;
        }
        case BH_MODEM_STATUS_STATE_ACTIVE: {
            bh_at_tx_status_t st = bh_at_tx_poll(&monitor->tx, now_ms);
            if (st == BH_AT_TX_STATUS_OK) {
                if (bh_at_tx_state(&monitor->tx) == BH_AT_TX_STATE_DONE) {
                    complete_step(monitor);
                    return advance_after_step(monitor, now_ms);
                }
                return BH_AT_TX_STATUS_OK;
            }
            if (st == BH_AT_TX_STATUS_BUSY) {
                return st;
            }
            monitor->result = (uint8_t)map_tx_failure(bh_at_tx_result(&monitor->tx));
            monitor->last_error_step = monitor->step;
            monitor->last_error_code = bh_at_tx_error_code(&monitor->tx);
            monitor->state = (uint8_t)BH_MODEM_STATUS_STATE_NEEDS_RESYNC;
            return st;
        }
        default:
            return BH_AT_TX_STATUS_INVALID_ARG;
    }
}

bh_at_tx_status_t bh_modem_status_cancel(bh_modem_status_monitor_t *monitor) {
    if (!monitor) {
        return BH_AT_TX_STATUS_INVALID_ARG;
    }
    if (monitor->state == (uint8_t)BH_MODEM_STATUS_STATE_ACTIVE) {
        bh_at_tx_status_t st = bh_at_tx_cancel(&monitor->tx);
        if (st == BH_AT_TX_STATUS_OK) {
            monitor->result = (uint8_t)BH_MODEM_STATUS_RESULT_CANCELLED;
            monitor->last_error_step = monitor->step;
            monitor->last_error_code = (uint32_t)BH_AT_ERROR_CODE_UNKNOWN;
            monitor->state = (uint8_t)BH_MODEM_STATUS_STATE_NEEDS_RESYNC;
        }
        return st;
    }
    if (monitor->state == (uint8_t)BH_MODEM_STATUS_STATE_NEEDS_RESYNC ||
        monitor->state == (uint8_t)BH_MODEM_STATUS_STATE_RESYNCING) {
        return BH_AT_TX_STATUS_OK;
    }
    return BH_AT_TX_STATUS_INVALID_ARG;
}

bh_at_tx_status_t bh_modem_status_resync(bh_modem_status_monitor_t *monitor,
                                         uint64_t now_ms) {
    if (!monitor || !monitor->tx.ops) {
        return BH_AT_TX_STATUS_INVALID_ARG;
    }
    if (monitor->state != (uint8_t)BH_MODEM_STATUS_STATE_NEEDS_RESYNC &&
        monitor->state != (uint8_t)BH_MODEM_STATUS_STATE_RESYNCING) {
        return BH_AT_TX_STATUS_INVALID_ARG;
    }
    bh_at_tx_status_t st = bh_at_tx_resync(&monitor->tx, now_ms,
                                           monitor->config.resync_quiet_ms);
    if (st == BH_AT_TX_STATUS_OK) {
        monitor->state = (uint8_t)BH_MODEM_STATUS_STATE_IDLE;
        monitor->result = (uint8_t)BH_MODEM_STATUS_RESULT_NONE;
    } else if (st == BH_AT_TX_STATUS_BUSY ||
               bh_at_tx_state(&monitor->tx) == BH_AT_TX_STATE_RESYNCING) {
        monitor->state = (uint8_t)BH_MODEM_STATUS_STATE_RESYNCING;
    }
    return st;
}

bh_modem_status_state_t bh_modem_status_state(const bh_modem_status_monitor_t *monitor) {
    if (!monitor) {
        return BH_MODEM_STATUS_STATE_IDLE;
    }
    return (bh_modem_status_state_t)monitor->state;
}

bh_modem_status_result_t bh_modem_status_result(const bh_modem_status_monitor_t *monitor) {
    if (!monitor) {
        return BH_MODEM_STATUS_RESULT_NONE;
    }
    return (bh_modem_status_result_t)monitor->result;
}

const bh_modem_status_snapshot_t *bh_modem_status_snapshot(const bh_modem_status_monitor_t *monitor) {
    if (!monitor) {
        return NULL;
    }
    return &monitor->snapshot;
}

uint32_t bh_modem_status_refresh_count(const bh_modem_status_monitor_t *monitor) {
    if (!monitor) {
        return 0U;
    }
    return monitor->refresh_count;
}

uint8_t bh_modem_status_failed_mask(const bh_modem_status_monitor_t *monitor) {
    if (!monitor) {
        return 0U;
    }
    return monitor->failed_mask;
}

uint8_t bh_modem_status_last_error_step(const bh_modem_status_monitor_t *monitor) {
    if (!monitor) {
        return (uint8_t)STEP_NONE;
    }
    return monitor->last_error_step;
}

uint32_t bh_modem_status_last_error_code(const bh_modem_status_monitor_t *monitor) {
    if (!monitor) {
        return (uint32_t)BH_AT_ERROR_CODE_UNKNOWN;
    }
    return monitor->last_error_code;
}
