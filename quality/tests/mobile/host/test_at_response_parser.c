#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "at_response_parser.h"

static bh_at_status_t feed_string(bh_at_parser_t *p, const char *s) {
    bh_at_status_t st = BH_AT_OK;
    while (*s != '\0') {
        bh_at_event_t evt;
        bh_at_status_t cur = bh_at_parser_feed(p, (uint8_t)(unsigned char)*s, &evt);
        if (cur != BH_AT_OK) {
            st = cur;
        }
        ++s;
    }
    return st;
}

static void test_positive_finals_and_info(void) {
    bh_at_parser_t p;
    bh_at_event_t evt;
    bh_at_parser_init(&p);

    assert(feed_string(&p, "\r\nOK\r\n") == BH_AT_OK);
    /* Reparse to inspect events one at a time. */
    bh_at_parser_reset(&p);
    const char *stream = "\r\nOK\r\n";
    int saw_ok = 0;
    for (const char *c = stream; *c != '\0'; ++c) {
        assert(bh_at_parser_feed(&p, (uint8_t)(unsigned char)*c, &evt) == BH_AT_OK);
        if (evt.kind == BH_AT_EVENT_FINAL_OK) {
            assert(strcmp(evt.line, "OK") == 0);
            assert(evt.line_len == 2U);
            saw_ok++;
        }
    }
    assert(saw_ok == 1);

    bh_at_parser_reset(&p);
    assert(bh_at_parser_feed(&p, 'E', &evt) == BH_AT_OK && evt.kind == BH_AT_EVENT_NONE);
    assert(bh_at_parser_feed(&p, 'R', &evt) == BH_AT_OK && evt.kind == BH_AT_EVENT_NONE);
    assert(bh_at_parser_feed(&p, 'R', &evt) == BH_AT_OK && evt.kind == BH_AT_EVENT_NONE);
    assert(bh_at_parser_feed(&p, 'O', &evt) == BH_AT_OK && evt.kind == BH_AT_EVENT_NONE);
    assert(bh_at_parser_feed(&p, 'R', &evt) == BH_AT_OK && evt.kind == BH_AT_EVENT_NONE);
    assert(bh_at_parser_feed(&p, '\r', &evt) == BH_AT_OK);
    assert(evt.kind == BH_AT_EVENT_FINAL_ERROR);
    assert(strcmp(evt.line, "ERROR") == 0);
    assert(evt.error_code == BH_AT_ERROR_CODE_UNKNOWN);
    /* Trailing LF is an empty line and is ignored. */
    assert(bh_at_parser_feed(&p, '\n', &evt) == BH_AT_OK && evt.kind == BH_AT_EVENT_NONE);

    /* CME / CMS error codes, including no-space and unknown text forms. */
    bh_at_parser_reset(&p);
    for (const char *c = "+CME ERROR: 10\r"; *c != '\0'; ++c) {
        assert(bh_at_parser_feed(&p, (uint8_t)(unsigned char)*c, &evt) == BH_AT_OK);
    }
    assert(evt.kind == BH_AT_EVENT_FINAL_CME_ERROR);
    assert(evt.error_code == 10);
    assert(strcmp(evt.line, "+CME ERROR: 10") == 0);

    bh_at_parser_reset(&p);
    for (const char *c = "+CMS ERROR: 500\n"; *c != '\0'; ++c) {
        assert(bh_at_parser_feed(&p, (uint8_t)(unsigned char)*c, &evt) == BH_AT_OK);
    }
    assert(evt.kind == BH_AT_EVENT_FINAL_CMS_ERROR);
    assert(evt.error_code == 500);
    assert(strcmp(evt.line, "+CMS ERROR: 500") == 0);

    bh_at_parser_reset(&p);
    for (const char *c = "+CME ERROR: SIM busy\r"; *c != '\0'; ++c) {
        assert(bh_at_parser_feed(&p, (uint8_t)(unsigned char)*c, &evt) == BH_AT_OK);
    }
    assert(evt.kind == BH_AT_EVENT_FINAL_CME_ERROR);
    assert(evt.error_code == BH_AT_ERROR_CODE_UNKNOWN);

    /* Solicit-info style line is not mistaken for a final or URC. */
    bh_at_parser_reset(&p);
    for (const char *c = "CONNECT 115200\r"; *c != '\0'; ++c) {
        assert(bh_at_parser_feed(&p, (uint8_t)(unsigned char)*c, &evt) == BH_AT_OK);
    }
    assert(evt.kind == BH_AT_EVENT_INFO);
    assert(strcmp(evt.line, "CONNECT 115200") == 0);
}

static void test_fragmented_input(void) {
    bh_at_parser_t p;
    bh_at_event_t evt;
    bh_at_parser_init(&p);

    const char *stream = "+CME ERROR: 4";
    for (const char *c = stream; *c != '\0'; ++c) {
        assert(bh_at_parser_feed(&p, (uint8_t)(unsigned char)*c, &evt) == BH_AT_OK);
        assert(evt.kind == BH_AT_EVENT_NONE);
    }
    assert(bh_at_parser_pending_len(&p) == (uint16_t)strlen(stream));
    assert(bh_at_parser_feed(&p, '\r', &evt) == BH_AT_OK);
    assert(evt.kind == BH_AT_EVENT_FINAL_CME_ERROR);
    assert(evt.error_code == 4);
    assert(bh_at_parser_feed(&p, '\n', &evt) == BH_AT_OK && evt.kind == BH_AT_EVENT_NONE);

    /* Split CR/LF and a blank line between a URC and the final code. */
    bh_at_parser_reset(&p);
    const char *frag = "RING\r";
    for (const char *c = frag; *c != '\0'; ++c) {
        assert(bh_at_parser_feed(&p, (uint8_t)(unsigned char)*c, &evt) == BH_AT_OK);
    }
    assert(evt.kind == BH_AT_EVENT_URC && strcmp(evt.line, "RING") == 0);
    assert(bh_at_parser_feed(&p, '\n', &evt) == BH_AT_OK && evt.kind == BH_AT_EVENT_NONE);
    const char *tail = "\nOK";
    for (const char *c = tail; *c != '\0'; ++c) {
        assert(bh_at_parser_feed(&p, (uint8_t)(unsigned char)*c, &evt) == BH_AT_OK);
    }
    assert(evt.kind == BH_AT_EVENT_NONE);
    assert(bh_at_parser_feed(&p, '\n', &evt) == BH_AT_OK);
    assert(evt.kind == BH_AT_EVENT_FINAL_OK);
}

static void test_unsolicited_classification_and_interleaving(void) {
    bh_at_parser_t p;
    bh_at_event_t evt;
    bh_at_parser_init(&p);

    const char *stream =
        "\r\n+CREG: 1,\"4045\",\"0A\"\r\n"
        "+CMTI: \"SM\",3\r\n"
        "RING\r\n"
        "+CSQ: 20,99\r\n"
        "OK\r\n";
    int urc_count = 0;
    int ok_count = 0;
    int info_count = 0;
    for (const char *c = stream; *c != '\0'; ++c) {
        assert(bh_at_parser_feed(&p, (uint8_t)(unsigned char)*c, &evt) == BH_AT_OK);
        if (evt.kind == BH_AT_EVENT_URC) {
            urc_count++;
        } else if (evt.kind == BH_AT_EVENT_FINAL_OK) {
            assert(strcmp(evt.line, "OK") == 0);
            ok_count++;
        } else if (evt.kind == BH_AT_EVENT_INFO) {
            info_count++;
        }
    }
    assert(urc_count == 4);
    assert(ok_count == 1);
    assert(info_count == 0);

    /* URC after the final code remains a URC for the next exchange. */
    bh_at_parser_reset(&p);
    stream = "OK\r\n+CMTI: \"SM\",4\r\n";
    int ok2 = 0, urc2 = 0;
    for (const char *c = stream; *c != '\0'; ++c) {
        assert(bh_at_parser_feed(&p, (uint8_t)(unsigned char)*c, &evt) == BH_AT_OK);
        if (evt.kind == BH_AT_EVENT_FINAL_OK) {
            ok2++;
        } else if (evt.kind == BH_AT_EVENT_URC) {
            urc2++;
            assert(strcmp(evt.line, "+CMTI: \"SM\",4") == 0);
        }
    }
    assert(ok2 == 1 && urc2 == 1);
}

static void test_malformed_and_overflow_recovery(void) {
    bh_at_parser_t p;
    bh_at_event_t evt;
    bh_at_parser_init(&p);

    /* Embedded NUL is malformed and discarded until end of line. */
    assert(bh_at_parser_feed(&p, 'O', &evt) == BH_AT_OK);
    assert(bh_at_parser_feed(&p, 'K', &evt) == BH_AT_OK);
    assert(bh_at_parser_feed(&p, '\0', &evt) == BH_AT_ERR_MALFORMED);
    assert(evt.kind == BH_AT_EVENT_NONE);
    assert(bh_at_parser_feed(&p, 'X', &evt) == BH_AT_OK);
    assert(bh_at_parser_feed(&p, '\r', &evt) == BH_AT_OK && evt.kind == BH_AT_EVENT_NONE);
    assert(bh_at_parser_feed(&p, '\n', &evt) == BH_AT_OK && evt.kind == BH_AT_EVENT_NONE);

    /* Control byte is malformed as well. */
    assert(bh_at_parser_feed(&p, 0x01U, &evt) == BH_AT_ERR_MALFORMED);
    assert(bh_at_parser_feed(&p, '\n', &evt) == BH_AT_OK);
    /* The parser recovers on the next line. */
    for (const char *c = "OK\r"; *c != '\0'; ++c) {
        assert(bh_at_parser_feed(&p, (uint8_t)(unsigned char)*c, &evt) == BH_AT_OK);
    }
    assert(evt.kind == BH_AT_EVENT_FINAL_OK);
    assert(bh_at_parser_feed(&p, '\n', &evt) == BH_AT_OK && evt.kind == BH_AT_EVENT_NONE);

    /* Oversized line overflows exactly once and does not overrun the buffer. */
    bh_at_parser_reset(&p);
    int overflow_count = 0;
    for (uint16_t i = 0U; i < (BH_AT_LINE_MAX + 32U); ++i) {
        bh_at_status_t st = bh_at_parser_feed(&p, 'A', &evt);
        if (st == BH_AT_ERR_OVERFLOW) {
            overflow_count++;
        } else {
            assert(st == BH_AT_OK);
        }
        assert(evt.kind == BH_AT_EVENT_NONE);
    }
    assert(overflow_count == 1);
    assert(bh_at_parser_feed(&p, '\r', &evt) == BH_AT_OK);
    assert(bh_at_parser_feed(&p, '\n', &evt) == BH_AT_OK);

    /* Recovery: subsequent response is parsed normally. */
    const char *next = "+CMS ERROR: 41\r\n";
    int saw_cms = 0;
    for (const char *c = next; *c != '\0'; ++c) {
        assert(bh_at_parser_feed(&p, (uint8_t)(unsigned char)*c, &evt) == BH_AT_OK);
        if (evt.kind == BH_AT_EVENT_FINAL_CMS_ERROR) {
            assert(evt.error_code == 41);
            saw_cms++;
        }
    }
    assert(saw_cms == 1);

    /* Maximum-size line still fits (BH_AT_LINE_MAX - 1 chars). */
    bh_at_parser_reset(&p);
    for (uint16_t i = 0U; i < (BH_AT_LINE_MAX - 1U); ++i) {
        assert(bh_at_parser_feed(&p, 'B', &evt) == BH_AT_OK);
    }
    assert(bh_at_parser_feed(&p, '\r', &evt) == BH_AT_OK);
    assert(evt.kind == BH_AT_EVENT_INFO);
    assert(evt.line_len == (BH_AT_LINE_MAX - 1U));
    assert((uint16_t)strlen(evt.line) == (BH_AT_LINE_MAX - 1U));
}

static void test_incomplete_and_reset(void) {
    bh_at_parser_t p;
    bh_at_event_t evt;
    bh_at_parser_init(&p);

    assert(feed_string(&p, "OK") == BH_AT_OK);
    assert(bh_at_parser_pending_len(&p) == 2U);
    assert(bh_at_parser_finish(&p, &evt) == BH_AT_ERR_INCOMPLETE);
    assert(evt.kind == BH_AT_EVENT_NONE);
    assert(bh_at_parser_pending_len(&p) == 0U);
    /* After finish reset, a new response parses cleanly. */
    for (const char *c = "OK\r\n"; *c != '\0'; ++c) {
        assert(bh_at_parser_feed(&p, (uint8_t)(unsigned char)*c, &evt) == BH_AT_OK);
    }
    assert(evt.kind == BH_AT_EVENT_NONE);

    bh_at_parser_reset(&p);
    for (const char *c = "OK\r"; *c != '\0'; ++c) {
        assert(bh_at_parser_feed(&p, (uint8_t)(unsigned char)*c, &evt) == BH_AT_OK);
    }
    assert(evt.kind == BH_AT_EVENT_FINAL_OK);
    assert(bh_at_parser_finish(&p, &evt) == BH_AT_OK);
    assert(evt.kind == BH_AT_EVENT_NONE);

    /* Finish also clears a discarding state after malformed input. */
    assert(bh_at_parser_feed(&p, 0x7FU, &evt) == BH_AT_ERR_MALFORMED);
    assert(bh_at_parser_finish(&p, &evt) == BH_AT_ERR_INCOMPLETE);
    assert(bh_at_parser_pending_len(&p) == 0U);

    /* Reset discards a partial line without producing an event. */
    assert(bh_at_parser_feed(&p, 'O', &evt) == BH_AT_OK);
    bh_at_parser_reset(&p);
    assert(bh_at_parser_pending_len(&p) == 0U);
    assert(bh_at_parser_finish(&p, &evt) == BH_AT_OK);

    assert(bh_at_parser_feed(NULL, 'A', &evt) == BH_AT_ERR_INVALID_ARG);
    assert(bh_at_parser_feed(&p, 'A', NULL) == BH_AT_ERR_INVALID_ARG);
    assert(bh_at_parser_finish(NULL, &evt) == BH_AT_ERR_INVALID_ARG);
    bh_at_parser_reset(NULL);
    assert(bh_at_parser_pending_len(NULL) == 0U);
}

int main(void) {
    test_positive_finals_and_info();
    test_fragmented_input();
    test_unsolicited_classification_and_interleaving();
    test_malformed_and_overflow_recovery();
    test_incomplete_and_reset();
    printf("AT_RESPONSE_PARSER_HOST_TESTS: ALL_PASSED\n");
    return 0;
}
