#include "bharat/stacks/scpi/scpi.h"

#define SCPI_MAX_VOLT_MV   60000
#define SCPI_MAX_CURR_MA   10000

static char to_upper(char c) {
    return (c >= 'a' && c <= 'z') ? (char)(c - ('a' - 'A')) : c;
}

static bool is_space(char c) {
    return c == ' ' || c == '\t';
}

static size_t append_str(char *out, size_t cap, size_t pos, const char *s) {
    if (!out || !s || pos >= cap) return pos;
    for (size_t i = 0u; s[i] != '\0' && pos + 1u < cap; i++) {
        out[pos++] = s[i];
    }
    out[pos] = '\0';
    return pos;
}

static size_t append_i32(char *out, size_t cap, size_t pos, int32_t v) {
    char tmp[16];
    size_t n = 0u;
    uint32_t mag;

    if (!out || pos >= cap) return pos;
    if (v < 0) {
        if (pos + 1u < cap) out[pos++] = '-';
        mag = (uint32_t)(-(v + 1)) + 1u;
    } else {
        mag = (uint32_t)v;
    }
    if (mag == 0u) {
        tmp[n++] = '0';
    } else {
        while (mag > 0u && n < sizeof(tmp)) {
            tmp[n++] = (char)('0' + (mag % 10u));
            mag /= 10u;
        }
    }
    while (n > 0u && pos + 1u < cap) {
        out[pos++] = tmp[--n];
    }
    out[pos] = '\0';
    return pos;
}

static size_t append_u64(char *out, size_t cap, size_t pos, uint64_t v) {
    char tmp[24];
    size_t n = 0u;
    if (!out || pos >= cap) return pos;
    if (v == 0u) {
        tmp[n++] = '0';
    } else {
        while (v > 0u && n < sizeof(tmp)) {
            tmp[n++] = (char)('0' + (v % 10u));
            v /= 10u;
        }
    }
    while (n > 0u && pos + 1u < cap) {
        out[pos++] = tmp[--n];
    }
    out[pos] = '\0';
    return pos;
}

static bool parse_i32(const char *arg, size_t len, int32_t *out) {
    if (!arg || !out || len == 0u) return false;
    size_t i = 0u;
    bool neg = false;
    if (arg[i] == '-') {
        neg = true;
        i++;
    } else if (arg[i] == '+') {
        i++;
    }
    if (i >= len) return false;

    uint64_t acc = 0u;
    const uint64_t limit = neg ? ((uint64_t)INT32_MAX + 1u) : (uint64_t)INT32_MAX;
    for (; i < len; i++) {
        if (arg[i] < '0' || arg[i] > '9') return false;
        acc = acc * 10u + (uint64_t)(arg[i] - '0');
        if (acc > limit) return false;
    }
    *out = neg ? (int32_t)(-(int64_t)acc) : (int32_t)acc;
    return true;
}

static bool str_eq_nocase(const char *a, size_t a_len, const char *b) {
    size_t i = 0u;
    while (b[i] != '\0') {
        if (i >= a_len || to_upper(a[i]) != to_upper(b[i])) return false;
        i++;
    }
    return i == a_len;
}

void bh_scpi_instr_reset(bh_scpi_instr_t *instr) {
    if (!instr) return;
    instr->target_voltage_mv = 0;
    instr->target_current_ma = 1000;
    instr->load_resistance_ohm = 10;
    instr->ambient_temp_dc = 250; /* 25.0 C */
    instr->output_enabled = false;
    instr->sample_head = 0u;
    instr->sample_count = 0u;
}

void bh_scpi_instr_clear_status(bh_scpi_instr_t *instr) {
    if (!instr) return;
    instr->esr = 0u;
    instr->err_head = 0u;
    instr->err_tail = 0u;
    instr->err_count = 0u;
}

void bh_scpi_instr_init(bh_scpi_instr_t *instr,
                        const char *idn,
                        uint64_t (*now_ns)(void *ctx),
                        void *clock_ctx) {
    if (!instr) return;
    for (size_t i = 0u; i < sizeof(*instr); i++) {
        ((uint8_t *)instr)[i] = 0u;
    }
    instr->idn = idn ? idn : "BharatOS,VirtLab-100,SN0001,1.0.0";
    instr->now_ns = now_ns;
    instr->clock_ctx = clock_ctx;
    bh_scpi_instr_reset(instr);
    bh_scpi_instr_clear_status(instr);
}

static int32_t measure_voltage_mv(const bh_scpi_instr_t *instr) {
    if (!instr->output_enabled) return 0;
    /* Clamp by constant-current compliance limit: V = min(Vset, Ilim * Rload) */
    const int64_t cc_mv = (int64_t)instr->target_current_ma * (int64_t)instr->load_resistance_ohm;
    return (cc_mv < instr->target_voltage_mv) ? (int32_t)cc_mv : instr->target_voltage_mv;
}

static int32_t measure_current_ma(const bh_scpi_instr_t *instr) {
    if (!instr->output_enabled || instr->load_resistance_ohm <= 0) return 0;
    const int32_t v_mv = measure_voltage_mv(instr);
    return v_mv / instr->load_resistance_ohm;
}

static int32_t measure_power_mw(const bh_scpi_instr_t *instr) {
    const int64_t p_mw = ((int64_t)measure_voltage_mv(instr) * (int64_t)measure_current_ma(instr)) / 1000;
    return (int32_t)p_mw;
}

static int32_t measure_temp_dc(const bh_scpi_instr_t *instr) {
    /* Simple thermal rise proportional to power (1 dC per 100 mW) */
    return instr->ambient_temp_dc + (measure_power_mw(instr) / 100);
}

/* Split colon-separated header path into up to 4 segments. */
static size_t split_header(const char *hdr, size_t len,
                           const char *segs[4], size_t seg_lens[4]) {
    size_t count = 0u;
    size_t i = 0u;
    if (i < len && hdr[i] == ':') i++; /* optional leading ':' */
    while (i < len && count < 4u) {
        size_t start = i;
        while (i < len && hdr[i] != ':') i++;
        if (i == start) return 0u; /* empty segment */
        segs[count] = hdr + start;
        seg_lens[count] = i - start;
        count++;
        if (i < len && hdr[i] == ':') {
            i++;
            if (i == len) return 0u; /* trailing ':' */
        }
    }
    return (i == len) ? count : 0u;
}

static bool dispatch_one(bh_scpi_instr_t *instr,
                         const char *cmd,
                         size_t len,
                         char *out,
                         size_t out_cap,
                         size_t *out_pos,
                         bool *wrote_resp) {
    *wrote_resp = false;
    while (len > 0u && is_space(cmd[0])) { cmd++; len--; }
    while (len > 0u && is_space(cmd[len - 1u])) { len--; }
    if (len == 0u) return true;

    /* Separate header from optional argument */
    size_t hdr_len = 0u;
    while (hdr_len < len && !is_space(cmd[hdr_len])) hdr_len++;
    const char *hdr = cmd;

    size_t arg_off = hdr_len;
    while (arg_off < len && is_space(cmd[arg_off])) arg_off++;
    const char *arg = cmd + arg_off;
    size_t arg_len = len - arg_off;

    bool is_query = false;
    if (hdr_len > 0u && hdr[hdr_len - 1u] == '?') {
        is_query = true;
        hdr_len--;
    }

    /* IEEE 488.2 common commands */
    if (hdr_len > 0u && hdr[0] == '*') {
        if (is_query && str_eq_nocase(hdr, hdr_len, "*IDN") && arg_len == 0u) {
            *out_pos = append_str(out, out_cap, *out_pos, instr->idn);
            *wrote_resp = true;
            return true;
        }
        if (!is_query && str_eq_nocase(hdr, hdr_len, "*RST") && arg_len == 0u) {
            bh_scpi_instr_reset(instr);
            return true;
        }
        if (!is_query && str_eq_nocase(hdr, hdr_len, "*CLS") && arg_len == 0u) {
            bh_scpi_instr_clear_status(instr);
            return true;
        }
        if (is_query && str_eq_nocase(hdr, hdr_len, "*ESR") && arg_len == 0u) {
            uint32_t v = instr->esr;
            instr->esr = 0u;
            *out_pos = append_i32(out, out_cap, *out_pos, (int32_t)v);
            *wrote_resp = true;
            return true;
        }
        if (is_query && str_eq_nocase(hdr, hdr_len, "*OPC") && arg_len == 0u) {
            instr->esr |= BH_SCPI_ESR_OPC;
            *out_pos = append_str(out, out_cap, *out_pos, "1");
            *wrote_resp = true;
            return true;
        }
        if (is_query && str_eq_nocase(hdr, hdr_len, "*TST") && arg_len == 0u) {
            *out_pos = append_str(out, out_cap, *out_pos, "0");
            *wrote_resp = true;
            return true;
        }
        bh_scpi_push_error(instr, BH_SCPI_ERR_UNDEFINED_HEADER, "Undefined header");
        return false;
    }

    const char *segs[4];
    size_t seg_lens[4];
    const size_t nsegs = split_header(hdr, hdr_len, segs, seg_lens);
    if (nsegs == 0u) {
        bh_scpi_push_error(instr, BH_SCPI_ERR_SYNTAX, "Syntax error");
        return false;
    }

    /* SOUR:VOLT / SOUR:CURR */
    if (nsegs == 2u && bh_scpi_match_mnemonic(segs[0], seg_lens[0], "SOUR", "SOURCE")) {
        if (bh_scpi_match_mnemonic(segs[1], seg_lens[1], "VOLT", "VOLTAGE")) {
            if (is_query) {
                if (arg_len != 0u) {
                    bh_scpi_push_error(instr, BH_SCPI_ERR_SYNTAX, "Unexpected parameter");
                    return false;
                }
                *out_pos = append_i32(out, out_cap, *out_pos, instr->target_voltage_mv);
                *wrote_resp = true;
                return true;
            }
            int32_t mv = 0;
            if (!parse_i32(arg, arg_len, &mv)) {
                bh_scpi_push_error(instr, BH_SCPI_ERR_ILLEGAL_PARAM, "Illegal parameter value");
                return false;
            }
            if (mv < 0 || mv > SCPI_MAX_VOLT_MV) {
                bh_scpi_push_error(instr, BH_SCPI_ERR_DATA_OUT_OF_RANGE, "Data out of range");
                return false;
            }
            instr->target_voltage_mv = mv;
            return true;
        }
        if (bh_scpi_match_mnemonic(segs[1], seg_lens[1], "CURR", "CURRENT")) {
            if (is_query) {
                if (arg_len != 0u) {
                    bh_scpi_push_error(instr, BH_SCPI_ERR_SYNTAX, "Unexpected parameter");
                    return false;
                }
                *out_pos = append_i32(out, out_cap, *out_pos, instr->target_current_ma);
                *wrote_resp = true;
                return true;
            }
            int32_t ma = 0;
            if (!parse_i32(arg, arg_len, &ma)) {
                bh_scpi_push_error(instr, BH_SCPI_ERR_ILLEGAL_PARAM, "Illegal parameter value");
                return false;
            }
            if (ma < 0 || ma > SCPI_MAX_CURR_MA) {
                bh_scpi_push_error(instr, BH_SCPI_ERR_DATA_OUT_OF_RANGE, "Data out of range");
                return false;
            }
            instr->target_current_ma = ma;
            return true;
        }
    }

    /* OUTP ON|OFF|1|0 */
    if (nsegs == 1u && bh_scpi_match_mnemonic(segs[0], seg_lens[0], "OUTP", "OUTPUT")) {
        if (is_query) {
            if (arg_len != 0u) {
                bh_scpi_push_error(instr, BH_SCPI_ERR_SYNTAX, "Unexpected parameter");
                return false;
            }
            *out_pos = append_str(out, out_cap, *out_pos, instr->output_enabled ? "1" : "0");
            *wrote_resp = true;
            return true;
        }
        if (str_eq_nocase(arg, arg_len, "ON") || str_eq_nocase(arg, arg_len, "1")) {
            instr->output_enabled = true;
            return true;
        }
        if (str_eq_nocase(arg, arg_len, "OFF") || str_eq_nocase(arg, arg_len, "0")) {
            instr->output_enabled = false;
            return true;
        }
        bh_scpi_push_error(instr, BH_SCPI_ERR_ILLEGAL_PARAM, "Illegal parameter value");
        return false;
    }

    /* MEAS:VOLT? / MEAS:CURR? / MEAS:POW? / MEAS:TEMP? (records sample) */
    if (nsegs == 2u && is_query && arg_len == 0u &&
        bh_scpi_match_mnemonic(segs[0], seg_lens[0], "MEAS", "MEASURE")) {
        int32_t val = 0;
        bh_scpi_channel_t ch;
        if (bh_scpi_match_mnemonic(segs[1], seg_lens[1], "VOLT", "VOLTAGE")) {
            val = measure_voltage_mv(instr);
            ch = BH_SCPI_CH_VOLTAGE_MV;
        } else if (bh_scpi_match_mnemonic(segs[1], seg_lens[1], "CURR", "CURRENT")) {
            val = measure_current_ma(instr);
            ch = BH_SCPI_CH_CURRENT_MA;
        } else if (bh_scpi_match_mnemonic(segs[1], seg_lens[1], "POW", "POWER")) {
            val = measure_power_mw(instr);
            ch = BH_SCPI_CH_POWER_MW;
        } else if (bh_scpi_match_mnemonic(segs[1], seg_lens[1], "TEMP", "TEMPERATURE")) {
            val = measure_temp_dc(instr);
            ch = BH_SCPI_CH_TEMP_DC;
        } else {
            bh_scpi_push_error(instr, BH_SCPI_ERR_UNDEFINED_HEADER, "Undefined header");
            return false;
        }
        bh_scpi_record_sample(instr, ch, val);
        *out_pos = append_i32(out, out_cap, *out_pos, val);
        *wrote_resp = true;
        return true;
    }

    /* DATA:COUN? / DATA:LAST? / DATA:CLE */
    if (nsegs == 2u && bh_scpi_match_mnemonic(segs[0], seg_lens[0], "DATA", "DATA")) {
        if (is_query && arg_len == 0u && bh_scpi_match_mnemonic(segs[1], seg_lens[1], "COUN", "COUNT")) {
            *out_pos = append_u64(out, out_cap, *out_pos, (uint64_t)instr->sample_count);
            *wrote_resp = true;
            return true;
        }
        if (is_query && arg_len == 0u && bh_scpi_match_mnemonic(segs[1], seg_lens[1], "LAST", "LAST")) {
            bh_scpi_sample_t s;
            if (instr->sample_count == 0u ||
                !bh_scpi_get_sample(instr, instr->sample_count - 1u, &s)) {
                bh_scpi_push_error(instr, BH_SCPI_ERR_HARDWARE, "No samples recorded");
                return false;
            }
            *out_pos = append_u64(out, out_cap, *out_pos, s.timestamp_ns);
            *out_pos = append_str(out, out_cap, *out_pos, ",");
            *out_pos = append_u64(out, out_cap, *out_pos, (uint64_t)s.channel);
            *out_pos = append_str(out, out_cap, *out_pos, ",");
            *out_pos = append_i32(out, out_cap, *out_pos, s.value);
            *wrote_resp = true;
            return true;
        }
        if (!is_query && arg_len == 0u && bh_scpi_match_mnemonic(segs[1], seg_lens[1], "CLE", "CLEAR")) {
            instr->sample_head = 0u;
            instr->sample_count = 0u;
            return true;
        }
    }

    /* SYST:ERR? / SYST:ERR:COUN? */
    if (bh_scpi_match_mnemonic(segs[0], seg_lens[0], "SYST", "SYSTEM")) {
        if (nsegs == 2u && is_query && arg_len == 0u &&
            bh_scpi_match_mnemonic(segs[1], seg_lens[1], "ERR", "ERROR")) {
            bh_scpi_error_t err;
            (void)bh_scpi_pop_error(instr, &err);
            *out_pos = append_i32(out, out_cap, *out_pos, err.code);
            *out_pos = append_str(out, out_cap, *out_pos, ",\"");
            *out_pos = append_str(out, out_cap, *out_pos, err.msg);
            *out_pos = append_str(out, out_cap, *out_pos, "\"");
            *wrote_resp = true;
            return true;
        }
        if (nsegs == 3u && is_query && arg_len == 0u &&
            bh_scpi_match_mnemonic(segs[1], seg_lens[1], "ERR", "ERROR") &&
            bh_scpi_match_mnemonic(segs[2], seg_lens[2], "COUN", "COUNT")) {
            *out_pos = append_u64(out, out_cap, *out_pos, (uint64_t)instr->err_count);
            *wrote_resp = true;
            return true;
        }
    }

    bh_scpi_push_error(instr, BH_SCPI_ERR_UNDEFINED_HEADER, "Undefined header");
    return false;
}

int bh_scpi_process_line(bh_scpi_instr_t *instr,
                         const char *line,
                         char *out_resp,
                         size_t out_cap) {
    if (!instr || !line || !out_resp || out_cap == 0u) {
        return -1;
    }
    out_resp[0] = '\0';

    /* Bounded scan: reject oversized command lines cleanly */
    size_t len = 0u;
    while (line[len] != '\0' && len <= BH_SCPI_MAX_CMD_LEN) {
        len++;
    }
    if (len > BH_SCPI_MAX_CMD_LEN) {
        bh_scpi_push_error(instr, BH_SCPI_ERR_COMMAND, "Command too long");
        return 0;
    }
    while (len > 0u && (line[len - 1u] == '\n' || line[len - 1u] == '\r')) {
        len--;
    }

    size_t out_pos = 0u;
    bool any_resp = false;
    size_t i = 0u;
    while (i < len) {
        size_t start = i;
        while (i < len && line[i] != ';') i++;
        char one_buf[BH_SCPI_MAX_RESP_LEN];
        size_t one_pos = 0u;
        bool wrote = false;
        one_buf[0] = '\0';
        (void)dispatch_one(instr, line + start, i - start, one_buf, sizeof(one_buf), &one_pos, &wrote);
        if (wrote) {
            if (any_resp) {
                out_pos = append_str(out_resp, out_cap, out_pos, ";");
            }
            out_pos = append_str(out_resp, out_cap, out_pos, one_buf);
            any_resp = true;
        }
        if (i < len && line[i] == ';') i++;
    }

    return (int)out_pos;
}
