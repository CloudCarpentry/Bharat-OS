#include "at_response_parser.h"

#include <stddef.h>

static void clear_event(bh_at_event_t *out) {
    if (!out) {
        return;
    }
    out->kind = BH_AT_EVENT_NONE;
    out->error_code = BH_AT_ERROR_CODE_UNKNOWN;
    out->line_len = 0U;
    out->line = NULL;
}

void bh_at_parser_reset(bh_at_parser_t *parser) {
    if (!parser) {
        return;
    }
    parser->line[0] = '\0';
    parser->line_len = 0U;
    parser->discarding = 0U;
    parser->reserved = 0U;
}

void bh_at_parser_init(bh_at_parser_t *parser) {
    bh_at_parser_reset(parser);
}

uint16_t bh_at_parser_pending_len(const bh_at_parser_t *parser) {
    if (!parser) {
        return 0U;
    }
    return parser->line_len;
}

static int str_eq(const char *s, const char *lit) {
    while (*lit != '\0') {
        if (*s != *lit) {
            return 0;
        }
        ++s;
        ++lit;
    }
    return (*s == '\0') ? 1 : 0;
}

static int str_starts_with(const char *s, const char *prefix) {
    while (*prefix != '\0') {
        if (*s != *prefix) {
            return 0;
        }
        ++s;
        ++prefix;
    }
    return 1;
}

static int is_digit(char c) {
    return (c >= '0' && c <= '9') ? 1 : 0;
}

static int32_t parse_error_code(const char *s) {
    while (*s == ' ') {
        ++s;
    }
    if (!is_digit(*s)) {
        return BH_AT_ERROR_CODE_UNKNOWN;
    }
    uint32_t value = 0U;
    uint32_t digits = 0U;
    while (is_digit(*s)) {
        if (digits >= 6U) {
            return BH_AT_ERROR_CODE_UNKNOWN;
        }
        value = (value * 10U) + (uint32_t)(*s - '0');
        ++digits;
        ++s;
    }
    return (int32_t)value;
}

static bh_at_event_kind_t classify_line(const char *line, int32_t *error_code) {
    *error_code = BH_AT_ERROR_CODE_UNKNOWN;

    if (str_eq(line, "OK")) {
        return BH_AT_EVENT_FINAL_OK;
    }
    if (str_eq(line, "ERROR")) {
        return BH_AT_EVENT_FINAL_ERROR;
    }
    if (str_starts_with(line, "+CME ERROR:")) {
        *error_code = parse_error_code(line + 11);
        return BH_AT_EVENT_FINAL_CME_ERROR;
    }
    if (str_starts_with(line, "+CMS ERROR:")) {
        *error_code = parse_error_code(line + 11);
        return BH_AT_EVENT_FINAL_CMS_ERROR;
    }

    /* Unsolicited result codes (URCs) do not end the command exchange. */
    if (str_eq(line, "RING") || str_eq(line, "NO CARRIER") ||
        str_eq(line, "NO ANSWER") || str_eq(line, "BUSY") ||
        str_eq(line, "RDY") || str_eq(line, "SMS Ready") ||
        str_eq(line, "Call Ready")) {
        return BH_AT_EVENT_URC;
    }
    if (str_starts_with(line, "+CMTI:") || str_starts_with(line, "+CMT:") ||
        str_starts_with(line, "+CDS:") || str_starts_with(line, "+CDSI:") ||
        str_starts_with(line, "+CREG:") || str_starts_with(line, "+CGREG:") ||
        str_starts_with(line, "+CEREG:") || str_starts_with(line, "+CSQ:") ||
        str_starts_with(line, "+CPIN:") || str_starts_with(line, "+CIPRXGET:") ||
        str_starts_with(line, "+PDP:") || str_starts_with(line, "+CGATT:") ||
        str_starts_with(line, "+COPS:") || str_starts_with(line, "+CUSD:") ||
        str_starts_with(line, "+CLIP:") || str_starts_with(line, "+CCWA:")) {
        return BH_AT_EVENT_URC;
    }

    return BH_AT_EVENT_INFO;
}

static bh_at_status_t complete_line(bh_at_parser_t *parser, bh_at_event_t *out) {
    int32_t error_code = BH_AT_ERROR_CODE_UNKNOWN;
    uint16_t len = parser->line_len;

    parser->line[len] = '\0';
    bh_at_event_kind_t kind = classify_line(parser->line, &error_code);

    out->kind = kind;
    out->error_code = error_code;
    out->line_len = len;
    out->line = parser->line;

    parser->line_len = 0U;
    return BH_AT_OK;
}

bh_at_status_t bh_at_parser_feed(bh_at_parser_t *parser, uint8_t byte, bh_at_event_t *out) {
    if (!parser || !out) {
        return BH_AT_ERR_INVALID_ARG;
    }
    clear_event(out);

    if (parser->discarding) {
        if (byte == '\r' || byte == '\n') {
            parser->discarding = 0U;
            parser->line_len = 0U;
        }
        return BH_AT_OK;
    }

    if (byte == '\r' || byte == '\n') {
        if (parser->line_len == 0U) {
            return BH_AT_OK;
        }
        return complete_line(parser, out);
    }

    /* Only printable 7-bit ASCII is valid inside an AT response line. */
    if (byte < 0x20U || byte > 0x7EU) {
        parser->line_len = 0U;
        parser->discarding = 1U;
        return BH_AT_ERR_MALFORMED;
    }

    if (parser->line_len >= (BH_AT_LINE_MAX - 1U)) {
        parser->line_len = 0U;
        parser->discarding = 1U;
        return BH_AT_ERR_OVERFLOW;
    }

    parser->line[parser->line_len] = (char)byte;
    parser->line_len++;
    parser->line[parser->line_len] = '\0';
    return BH_AT_OK;
}

bh_at_status_t bh_at_parser_finish(bh_at_parser_t *parser, bh_at_event_t *out) {
    if (!parser || !out) {
        return BH_AT_ERR_INVALID_ARG;
    }
    clear_event(out);
    if (parser->line_len == 0U && parser->discarding == 0U) {
        return BH_AT_OK;
    }
    bh_at_parser_reset(parser);
    return BH_AT_ERR_INCOMPLETE;
}
