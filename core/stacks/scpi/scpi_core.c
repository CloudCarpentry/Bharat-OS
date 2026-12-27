#include "bharat/stacks/scpi/scpi.h"

static char to_upper(char c) {
    if (c >= 'a' && c <= 'z') {
        return (char)(c - ('a' - 'A'));
    }
    return c;
}

static size_t str_len(const char *s) {
    size_t n = 0u;
    if (!s) return 0u;
    while (s[n] != '\0') n++;
    return n;
}

static void str_copy_bounded(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0u) return;
    size_t i = 0u;
    if (src) {
        while (src[i] != '\0' && i + 1u < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static bool eq_nocase_n(const char *a, size_t a_len, const char *b) {
    const size_t b_len = str_len(b);
    if (a_len != b_len) return false;
    for (size_t i = 0u; i < a_len; i++) {
        if (to_upper(a[i]) != to_upper(b[i])) return false;
    }
    return true;
}

bool bh_scpi_match_mnemonic(const char *token,
                            size_t token_len,
                            const char *short_form,
                            const char *long_form) {
    if (!token || token_len == 0u) return false;
    if (short_form && eq_nocase_n(token, token_len, short_form)) return true;
    if (long_form && eq_nocase_n(token, token_len, long_form)) return true;
    return false;
}

void bh_scpi_push_error(bh_scpi_instr_t *instr, int32_t code, const char *msg) {
    if (!instr) return;

    if (code >= -199 && code <= -100) {
        instr->esr |= BH_SCPI_ESR_CME;
    } else if (code >= -299 && code <= -200) {
        instr->esr |= BH_SCPI_ESR_EXE;
    } else if (code >= -399 && code <= -300) {
        instr->esr |= BH_SCPI_ESR_DDE;
    }

    if (instr->err_count >= BH_SCPI_MAX_ERR_QUEUE) {
        /* IEEE 488.2: replace last entry with -350 Queue overflow. */
        size_t last = (instr->err_head + BH_SCPI_MAX_ERR_QUEUE - 1u) % BH_SCPI_MAX_ERR_QUEUE;
        instr->err_queue[last].code = BH_SCPI_ERR_QUEUE_OVERFLOW;
        str_copy_bounded(instr->err_queue[last].msg, BH_SCPI_MAX_ERR_MSG, "Queue overflow");
        return;
    }

    instr->err_queue[instr->err_head].code = code;
    str_copy_bounded(instr->err_queue[instr->err_head].msg, BH_SCPI_MAX_ERR_MSG, msg ? msg : "Error");
    instr->err_head = (instr->err_head + 1u) % BH_SCPI_MAX_ERR_QUEUE;
    instr->err_count++;
}

bool bh_scpi_pop_error(bh_scpi_instr_t *instr, bh_scpi_error_t *out_err) {
    if (!instr || !out_err) return false;
    if (instr->err_count == 0u) {
        out_err->code = BH_SCPI_ERR_NONE;
        str_copy_bounded(out_err->msg, BH_SCPI_MAX_ERR_MSG, "No error");
        return false;
    }
    *out_err = instr->err_queue[instr->err_tail];
    instr->err_tail = (instr->err_tail + 1u) % BH_SCPI_MAX_ERR_QUEUE;
    instr->err_count--;
    return true;
}

void bh_scpi_record_sample(bh_scpi_instr_t *instr,
                           bh_scpi_channel_t channel,
                           int32_t value) {
    if (!instr) return;
    uint64_t ts = instr->now_ns ? instr->now_ns(instr->clock_ctx) : 0ULL;
    instr->samples[instr->sample_head].timestamp_ns = ts;
    instr->samples[instr->sample_head].channel = (uint32_t)channel;
    instr->samples[instr->sample_head].value = value;
    instr->sample_head = (instr->sample_head + 1u) % BH_SCPI_MAX_SAMPLES;
    if (instr->sample_count < BH_SCPI_MAX_SAMPLES) {
        instr->sample_count++;
    }
}

bool bh_scpi_get_sample(const bh_scpi_instr_t *instr,
                        size_t index,
                        bh_scpi_sample_t *out_sample) {
    if (!instr || !out_sample || index >= instr->sample_count) return false;
    size_t start = (instr->sample_head + BH_SCPI_MAX_SAMPLES - instr->sample_count) % BH_SCPI_MAX_SAMPLES;
    size_t pos = (start + index) % BH_SCPI_MAX_SAMPLES;
    *out_sample = instr->samples[pos];
    return true;
}
