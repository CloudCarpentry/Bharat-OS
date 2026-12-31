#ifndef BHARAT_AT_RESPONSE_PARSER_H
#define BHARAT_AT_RESPONSE_PARSER_H

/*
 * Bounded, freestanding streaming AT response parser.
 *
 * The caller owns one bh_at_parser_t. It contains a fixed line buffer
 * (BH_AT_LINE_MAX bytes) and uses no dynamic allocation, locks, or OS calls.
 * Feed raw serial bytes one at a time and inspect the event for completed
 * lines. Final result codes and unsolicited result codes (URCs) are
 * classified separately and can arrive in any order in the same stream.
 */

#include <stdint.h>

#define BH_AT_LINE_MAX 128U
#define BH_AT_ERROR_CODE_UNKNOWN (-1)

typedef enum bh_at_status {
    BH_AT_OK = 0,
    BH_AT_ERR_INVALID_ARG = -1,
    BH_AT_ERR_OVERFLOW = -2,
    BH_AT_ERR_MALFORMED = -3,
    BH_AT_ERR_INCOMPLETE = -4
} bh_at_status_t;

typedef enum bh_at_event_kind {
    BH_AT_EVENT_NONE = 0,
    BH_AT_EVENT_INFO = 1,
    BH_AT_EVENT_URC = 2,
    BH_AT_EVENT_FINAL_OK = 3,
    BH_AT_EVENT_FINAL_ERROR = 4,
    BH_AT_EVENT_FINAL_CME_ERROR = 5,
    BH_AT_EVENT_FINAL_CMS_ERROR = 6
} bh_at_event_kind_t;

/*
 * Event produced for one completed line. `line` points into the parser's
 * buffer and stays valid until the next call to bh_at_parser_feed() or
 * bh_at_parser_reset(). `line_len` excludes the terminating NUL.
 * `error_code` is the numeric code for CME/CMS errors, or
 * BH_AT_ERROR_CODE_UNKNOWN when absent or non-numeric.
 */
typedef struct bh_at_event {
    bh_at_event_kind_t kind;
    int32_t error_code;
    uint16_t line_len;
    const char *line;
} bh_at_event_t;

typedef struct bh_at_parser {
    char line[BH_AT_LINE_MAX];
    uint16_t line_len;
    uint8_t discarding;
    uint8_t reserved;
} bh_at_parser_t;

#ifdef __cplusplus
extern "C" {
#endif

/* Clears all parser state. Safe to call on uninitialized storage. */
void bh_at_parser_init(bh_at_parser_t *parser);
void bh_at_parser_reset(bh_at_parser_t *parser);

/*
 * Feeds one raw byte. Returns BH_AT_OK when the byte was consumed (out->kind
 * is BH_AT_EVENT_NONE until a line completes). Returns BH_AT_ERR_OVERFLOW or
 * BH_AT_ERR_MALFORMED exactly once when the current line is rejected; the
 * parser then discards bytes until the next CR/LF and resumes cleanly.
 */
bh_at_status_t bh_at_parser_feed(bh_at_parser_t *parser, uint8_t byte, bh_at_event_t *out);

/*
 * Ends the current input burst. If a partial line is pending or the parser
 * was discarding a rejected line, returns BH_AT_ERR_INCOMPLETE and resets
 * the parser to idle so the next response parses cleanly.
 */
bh_at_status_t bh_at_parser_finish(bh_at_parser_t *parser, bh_at_event_t *out);

/* Returns the number of bytes currently buffered for an unfinished line. */
uint16_t bh_at_parser_pending_len(const bh_at_parser_t *parser);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_AT_RESPONSE_PARSER_H */
