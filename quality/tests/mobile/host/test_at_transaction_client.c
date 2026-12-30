#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "at_transaction_client.h"

#define FAKE_RX_CAP 1024U
#define FAKE_TX_CAP 512U
#define FAKE_URC_CAP 8U

typedef struct fake_serial {
    uint8_t rx[FAKE_RX_CAP];
    uint16_t rx_head;
    uint16_t rx_tail;
    char tx[FAKE_TX_CAP];
    uint16_t tx_len;
    uint16_t read_chunk;  /* 0 = no extra limit */
    uint16_t write_chunk; /* 0 = no extra limit */
    uint8_t write_blocked;
    uint8_t fail_write;
    uint8_t fail_read;
    uint64_t now_ms;

    char urcs[FAKE_URC_CAP][BH_AT_LINE_MAX];
    uint16_t urc_lens[FAKE_URC_CAP];
    uint16_t urc_count;
} fake_serial_t;

static void fake_reset(fake_serial_t *fs) {
    memset(fs, 0, sizeof(*fs));
    fs->now_ms = 1000ULL;
}

static void fake_rx_clear(fake_serial_t *fs) {
    fs->rx_head = 0U;
    fs->rx_tail = 0U;
}

static void fake_tx_clear(fake_serial_t *fs) {
    fs->tx_len = 0U;
    fs->tx[0] = '\0';
}

static void fake_push_rx(fake_serial_t *fs, const char *s) {
    uint16_t len = (uint16_t)strlen(s);
    assert((uint32_t)fs->rx_tail + (uint32_t)len <= FAKE_RX_CAP);
    for (uint16_t i = 0U; i < len; ++i) {
        fs->rx[fs->rx_tail] = (uint8_t)(unsigned char)s[i];
        fs->rx_tail++;
    }
}

static int32_t fake_write(void *ctx, const uint8_t *data, uint16_t len) {
    fake_serial_t *fs = (fake_serial_t *)ctx;
    if (fs->fail_write) {
        return -1;
    }
    if (fs->write_blocked) {
        return 0;
    }
    uint16_t n = len;
    if (fs->write_chunk > 0U && n > fs->write_chunk) {
        n = fs->write_chunk;
    }
    assert((uint32_t)fs->tx_len + (uint32_t)n <= FAKE_TX_CAP);
    for (uint16_t i = 0U; i < n; ++i) {
        fs->tx[fs->tx_len] = (char)data[i];
        fs->tx_len++;
    }
    fs->tx[fs->tx_len] = '\0';
    return (int32_t)n;
}

static int32_t fake_read(void *ctx, uint8_t *data, uint16_t max_len) {
    fake_serial_t *fs = (fake_serial_t *)ctx;
    if (fs->fail_read) {
        return -1;
    }
    uint16_t avail = (uint16_t)(fs->rx_tail - fs->rx_head);
    uint16_t n = (avail < max_len) ? avail : max_len;
    if (fs->read_chunk > 0U && n > fs->read_chunk) {
        n = fs->read_chunk;
    }
    for (uint16_t i = 0U; i < n; ++i) {
        data[i] = fs->rx[fs->rx_head];
        fs->rx_head++;
    }
    return (int32_t)n;
}

static void capture_urc(void *ctx, const char *line, uint16_t line_len) {
    fake_serial_t *fs = (fake_serial_t *)ctx;
    if (fs->urc_count >= FAKE_URC_CAP) {
        return;
    }
    uint16_t len = (line_len < (BH_AT_LINE_MAX - 1U))
                       ? line_len
                       : (uint16_t)(BH_AT_LINE_MAX - 1U);
    for (uint16_t i = 0U; i < len; ++i) {
        fs->urcs[fs->urc_count][i] = line[i];
    }
    fs->urcs[fs->urc_count][len] = '\0';
    fs->urc_lens[fs->urc_count] = len;
    fs->urc_count++;
}

static const bh_at_tx_ops_t g_ops = {
    .write = fake_write,
    .read = fake_read,
};

static void drive_until_done(fake_serial_t *fs, bh_at_tx_client_t *c) {
    int guard = 0;
    while (bh_at_tx_state(c) != BH_AT_TX_STATE_DONE && guard < 10000) {
        fs->now_ms += 1ULL;
        bh_at_tx_status_t st = bh_at_tx_poll(c, fs->now_ms);
        assert(st == BH_AT_TX_STATUS_OK);
        guard++;
    }
    assert(bh_at_tx_state(c) == BH_AT_TX_STATE_DONE);
}

static void run_transaction(fake_serial_t *fs,
                            bh_at_tx_client_t *c,
                            const char *cmd,
                            const char *prefix,
                            const char *rx,
                            uint32_t timeout_ms) {
    fake_rx_clear(fs);
    fake_tx_clear(fs);
    fs->urc_count = 0U;
    fake_push_rx(fs, rx);
    assert(bh_at_tx_start(c, cmd, prefix, timeout_ms, fs->now_ms) ==
           BH_AT_TX_STATUS_OK);
    drive_until_done(fs, c);
}

static void recover_resync(fake_serial_t *fs,
                           bh_at_tx_client_t *c,
                           uint32_t quiet_ms) {
    int guard = 0;
    while (bh_at_tx_state(c) != BH_AT_TX_STATE_IDLE && guard < 10000) {
        fs->now_ms += 1ULL;
        bh_at_tx_status_t st = bh_at_tx_resync(c, fs->now_ms, quiet_ms);
        assert(st == BH_AT_TX_STATUS_OK || st == BH_AT_TX_STATUS_BUSY);
        guard++;
    }
    assert(bh_at_tx_state(c) == BH_AT_TX_STATE_IDLE);
}

static void test_fragmented_echo_and_completion(void) {
    fake_serial_t fs;
    fake_reset(&fs);
    fs.read_chunk = 1U;
    fs.write_chunk = 2U;

    bh_at_tx_client_t c;
    bh_at_tx_init(&c, &g_ops, &fs, capture_urc, &fs);

    const char *rx =
        "\r\nAT+COPS?\r\n"
        "+COPS: 0,0,\"BharatSim\"\r\n"
        "OK\r\n";
    fake_push_rx(&fs, rx);
    assert(bh_at_tx_start(&c, "AT+COPS?", "+COPS:", 1000U, fs.now_ms) ==
           BH_AT_TX_STATUS_OK);
    assert(bh_at_tx_state(&c) == BH_AT_TX_STATE_SENDING);
    /* One in-flight transaction only. */
    assert(bh_at_tx_start(&c, "AT", NULL, 100U, fs.now_ms) ==
           BH_AT_TX_STATUS_BUSY);

    drive_until_done(&fs, &c);
    assert(bh_at_tx_result(&c) == BH_AT_TX_RESULT_OK);
    assert(bh_at_tx_echo_count(&c) == 1U);
    assert(bh_at_tx_urc_count(&c) == 0U);
    assert(fs.urc_count == 0U);
    assert(strcmp(fs.tx, "AT+COPS?\r") == 0);
    assert(fs.tx_len == 9U);

    uint16_t resp_len = 0U;
    const char *resp = bh_at_tx_response(&c, &resp_len);
    assert(strcmp(resp, "+COPS: 0,0,\"BharatSim\"") == 0);
    assert(resp_len == (uint16_t)strlen(resp));

    /* A completed transaction can be followed directly by the next one. */
    run_transaction(&fs, &c, "AT", NULL, "\r\nOK\r\n", 100U);
    assert(bh_at_tx_result(&c) == BH_AT_TX_RESULT_OK);
    assert(strcmp(fs.tx, "AT\r") == 0);
    assert(bh_at_tx_response(&c, &resp_len) != NULL);
    assert(resp_len == 0U);

    /* Repeated transactions with no echo and direct final code. */
    for (int i = 0; i < 3; ++i) {
        run_transaction(&fs, &c, "AT+CSQ", NULL, "OK\r\n", 100U);
        assert(bh_at_tx_result(&c) == BH_AT_TX_RESULT_OK);
    }
}

static void test_interleaved_urcs_and_solicited_prefix(void) {
    fake_serial_t fs;
    fake_reset(&fs);
    fs.read_chunk = 3U;
    fs.write_chunk = 5U;

    bh_at_tx_client_t c;
    bh_at_tx_init(&c, &g_ops, &fs, capture_urc, &fs);

    const char *rx =
        "AT+CSQ\r"
        "\r\n+CMTI: \"SM\",3\r\n"
        "+CSQ: 20,99\r\n"
        "RING\r\n"
        "OK\r\n";
    run_transaction(&fs, &c, "AT+CSQ", "+CSQ:", rx, 1000U);
    assert(bh_at_tx_result(&c) == BH_AT_TX_RESULT_OK);
    assert(bh_at_tx_echo_count(&c) == 1U);
    assert(bh_at_tx_urc_count(&c) == 2U);
    assert(fs.urc_count == 2U);
    assert(strcmp(fs.urcs[0], "+CMTI: \"SM\",3") == 0);
    assert(strcmp(fs.urcs[1], "RING") == 0);

    uint16_t resp_len = 0U;
    const char *resp = bh_at_tx_response(&c, &resp_len);
    assert(strcmp(resp, "+CSQ: 20,99") == 0);
    assert(resp_len == 11U);

    /* URC after the final code is still delivered as a URC. */
    fake_rx_clear(&fs);
    fs.urc_count = 0U;
    fake_push_rx(&fs, "OK\r\n+CMTI: \"SM\",4\r\n");
    assert(bh_at_tx_start(&c, "AT", NULL, 100U, fs.now_ms) ==
           BH_AT_TX_STATUS_OK);
    drive_until_done(&fs, &c);
    while (fs.rx_head != fs.rx_tail) {
        fs.now_ms += 1ULL;
        assert(bh_at_tx_poll(&c, fs.now_ms) == BH_AT_TX_STATUS_OK);
    }
    assert(bh_at_tx_urc_count(&c) == 1U);
    assert(fs.urc_count == 1U);
    assert(strcmp(fs.urcs[0], "+CMTI: \"SM\",4") == 0);
}

static void test_completion_errors(void) {
    fake_serial_t fs;
    fake_reset(&fs);
    bh_at_tx_client_t c;
    bh_at_tx_init(&c, &g_ops, &fs, NULL, NULL);

    run_transaction(&fs, &c, "AT", NULL, "ERROR\r\n", 100U);
    assert(bh_at_tx_result(&c) == BH_AT_TX_RESULT_ERROR);
    assert(bh_at_tx_error_code(&c) == (uint32_t)BH_AT_ERROR_CODE_UNKNOWN);

    run_transaction(&fs, &c, "AT", NULL, "+CME ERROR: 10\r\n", 100U);
    assert(bh_at_tx_result(&c) == BH_AT_TX_RESULT_CME_ERROR);
    assert(bh_at_tx_error_code(&c) == 10U);

    run_transaction(&fs, &c, "AT", NULL, "+CMS ERROR: 500\r\n", 100U);
    assert(bh_at_tx_result(&c) == BH_AT_TX_RESULT_CMS_ERROR);
    assert(bh_at_tx_error_code(&c) == 500U);

    /* INFO lines are captured in bounded response text. */
    run_transaction(&fs, &c, "AT", NULL, "CONNECT 115200\r\nOK\r\n", 100U);
    assert(bh_at_tx_result(&c) == BH_AT_TX_RESULT_OK);
    uint16_t resp_len = 0U;
    assert(strcmp(bh_at_tx_response(&c, &resp_len), "CONNECT 115200") == 0);
    assert(resp_len == 14U);
}

static void test_overflow_malformed_and_recovery(void) {
    fake_serial_t fs;
    fake_reset(&fs);
    bh_at_tx_client_t c;
    bh_at_tx_init(&c, &g_ops, &fs, capture_urc, &fs);

    /* Parser line overflow fails the transaction and requires recovery. */
    char big[200];
    memset(big, 'A', sizeof(big) - 1U);
    big[sizeof(big) - 1U] = '\0';
    fake_rx_clear(&fs);
    fake_push_rx(&fs, big);
    fake_push_rx(&fs, "\r\nOK\r\n");
    assert(bh_at_tx_start(&c, "AT", NULL, 1000U, fs.now_ms) ==
           BH_AT_TX_STATUS_OK);
    bh_at_tx_status_t st = BH_AT_TX_STATUS_OK;
    int guard = 0;
    while (bh_at_tx_state(&c) != BH_AT_TX_STATE_NEEDS_RESYNC && guard < 100) {
        fs.now_ms += 1ULL;
        st = bh_at_tx_poll(&c, fs.now_ms);
        guard++;
    }
    assert(st == BH_AT_TX_STATUS_OVERFLOW);
    assert(bh_at_tx_result(&c) == BH_AT_TX_RESULT_OVERFLOW);
    assert(bh_at_tx_state(&c) == BH_AT_TX_STATE_NEEDS_RESYNC);
    assert(bh_at_tx_start(&c, "AT", NULL, 100U, fs.now_ms) ==
           BH_AT_TX_STATUS_BUSY);

    recover_resync(&fs, &c, 10U);
    run_transaction(&fs, &c, "AT", NULL, "\r\nOK\r\n", 100U);
    assert(bh_at_tx_result(&c) == BH_AT_TX_RESULT_OK);

    /* Bounded response buffer overflow also fails closed. */
    char line[80];
    memset(line, 'B', sizeof(line) - 1U);
    line[sizeof(line) - 1U] = '\0';
    fake_rx_clear(&fs);
    for (int i = 0; i < 4; ++i) {
        fake_push_rx(&fs, line);
        fake_push_rx(&fs, "\r\n");
    }
    fake_push_rx(&fs, "OK\r\n");
    assert(bh_at_tx_start(&c, "AT", NULL, 1000U, fs.now_ms) ==
           BH_AT_TX_STATUS_OK);
    st = BH_AT_TX_STATUS_OK;
    guard = 0;
    while (bh_at_tx_state(&c) != BH_AT_TX_STATE_NEEDS_RESYNC && guard < 100) {
        fs.now_ms += 1ULL;
        st = bh_at_tx_poll(&c, fs.now_ms);
        guard++;
    }
    assert(st == BH_AT_TX_STATUS_RESPONSE_OVERFLOW);
    assert(bh_at_tx_result(&c) == BH_AT_TX_RESULT_RESPONSE_OVERFLOW);
    recover_resync(&fs, &c, 10U);

    /* Malformed control byte fails the transaction, then recovery works. */
    fake_rx_clear(&fs);
    fake_push_rx(&fs, "O\x01K\r\nOK\r\n");
    assert(bh_at_tx_start(&c, "AT", NULL, 1000U, fs.now_ms) ==
           BH_AT_TX_STATUS_OK);
    st = BH_AT_TX_STATUS_OK;
    guard = 0;
    while (bh_at_tx_state(&c) != BH_AT_TX_STATE_NEEDS_RESYNC && guard < 100) {
        fs.now_ms += 1ULL;
        st = bh_at_tx_poll(&c, fs.now_ms);
        guard++;
    }
    assert(st == BH_AT_TX_STATUS_MALFORMED);
    assert(bh_at_tx_result(&c) == BH_AT_TX_RESULT_MALFORMED);
    recover_resync(&fs, &c, 10U);

    run_transaction(&fs, &c, "AT+CSQ", "+CSQ:",
                    "\r\n+CSQ: 15,99\r\nOK\r\n", 100U);
    assert(bh_at_tx_result(&c) == BH_AT_TX_RESULT_OK);
    uint16_t resp_len = 0U;
    assert(strcmp(bh_at_tx_response(&c, &resp_len), "+CSQ: 15,99") == 0);
}

static void test_timeout_and_late_reply_rejection(void) {
    fake_serial_t fs;
    fake_reset(&fs);
    fs.now_ms = 1000ULL;
    fs.read_chunk = 0U;
    bh_at_tx_client_t c;
    bh_at_tx_init(&c, &g_ops, &fs, capture_urc, &fs);

    assert(bh_at_tx_start(&c, "AT+CSQ", "+CSQ:", 50U, 1000ULL) ==
           BH_AT_TX_STATUS_OK);
    assert(bh_at_tx_poll(&c, 1010ULL) == BH_AT_TX_STATUS_OK);
    assert(bh_at_tx_state(&c) == BH_AT_TX_STATE_WAITING);
    assert(bh_at_tx_poll(&c, 1049ULL) == BH_AT_TX_STATUS_OK);
    assert(bh_at_tx_state(&c) == BH_AT_TX_STATE_WAITING);
    assert(bh_at_tx_poll(&c, 1050ULL) == BH_AT_TX_STATUS_TIMEOUT);
    assert(bh_at_tx_state(&c) == BH_AT_TX_STATE_NEEDS_RESYNC);
    assert(bh_at_tx_result(&c) == BH_AT_TX_RESULT_TIMEOUT);
    assert(bh_at_tx_start(&c, "AT", NULL, 100U, 1050ULL) ==
           BH_AT_TX_STATUS_BUSY);

    /* A late reply arrives during resync and must be discarded. */
    fake_push_rx(&fs, "\r\n+CSQ: 1,1\r\nOK\r\n");
    assert(bh_at_tx_resync(&c, 1060ULL, 20U) == BH_AT_TX_STATUS_BUSY);
    assert(bh_at_tx_state(&c) == BH_AT_TX_STATE_RESYNCING);
    assert(fs.rx_head == fs.rx_tail);
    assert(bh_at_tx_resync(&c, 1070ULL, 20U) == BH_AT_TX_STATUS_BUSY);
    assert(bh_at_tx_state(&c) == BH_AT_TX_STATE_RESYNCING);
    /* New transactions stay refused while recovery is incomplete. */
    assert(bh_at_tx_start(&c, "AT", NULL, 100U, 1070ULL) ==
           BH_AT_TX_STATUS_BUSY);
    assert(bh_at_tx_resync(&c, 1080ULL, 20U) == BH_AT_TX_STATUS_OK);
    assert(bh_at_tx_state(&c) == BH_AT_TX_STATE_IDLE);

    /* The discarded late reply cannot finish the next transaction. */
    assert(bh_at_tx_start(&c, "AT+CSQ", "+CSQ:", 100U, 1091ULL) ==
           BH_AT_TX_STATUS_OK);
    assert(bh_at_tx_poll(&c, 1092ULL) == BH_AT_TX_STATUS_OK);
    assert(bh_at_tx_state(&c) == BH_AT_TX_STATE_WAITING);
    assert(bh_at_tx_result(&c) == BH_AT_TX_RESULT_NONE);
    uint16_t resp_len = 0U;
    assert(bh_at_tx_response(&c, &resp_len) != NULL);
    assert(resp_len == 0U);
    assert(bh_at_tx_urc_count(&c) == 0U);

    fake_push_rx(&fs, "\r\n+CSQ: 2,2\r\nOK\r\n");
    drive_until_done(&fs, &c);
    assert(bh_at_tx_result(&c) == BH_AT_TX_RESULT_OK);
    assert(strcmp(bh_at_tx_response(&c, &resp_len), "+CSQ: 2,2") == 0);
}

static void test_cancel_and_blocked_write_timeout(void) {
    fake_serial_t fs;
    fake_reset(&fs);
    bh_at_tx_client_t c;
    bh_at_tx_init(&c, &g_ops, &fs, capture_urc, &fs);

    fs.write_blocked = 1U;
    assert(bh_at_tx_start(&c, "AT", NULL, 100U, 2000ULL) ==
           BH_AT_TX_STATUS_OK);
    assert(bh_at_tx_poll(&c, 2001ULL) == BH_AT_TX_STATUS_OK);
    assert(bh_at_tx_state(&c) == BH_AT_TX_STATE_SENDING);
    assert(fs.tx_len == 0U);
    assert(bh_at_tx_poll(&c, 2010ULL) == BH_AT_TX_STATUS_OK);
    assert(bh_at_tx_state(&c) == BH_AT_TX_STATE_SENDING);
    assert(bh_at_tx_cancel(&c) == BH_AT_TX_STATUS_OK);
    assert(bh_at_tx_state(&c) == BH_AT_TX_STATE_NEEDS_RESYNC);
    assert(bh_at_tx_result(&c) == BH_AT_TX_RESULT_CANCELLED);
    assert(bh_at_tx_start(&c, "AT", NULL, 100U, 2010ULL) ==
           BH_AT_TX_STATUS_BUSY);
    assert(bh_at_tx_cancel(&c) == BH_AT_TX_STATUS_OK);

    /* A stale OK during recovery is discarded. */
    fs.write_blocked = 0U;
    fake_push_rx(&fs, "OK\r\n");
    fs.now_ms = 2010ULL;
    recover_resync(&fs, &c, 5U);
    run_transaction(&fs, &c, "AT", NULL, "\r\nOK\r\n", 100U);
    assert(bh_at_tx_result(&c) == BH_AT_TX_RESULT_OK);

    /* A blocked write reaches the caller-provided deadline without spinning. */
    fs.write_blocked = 1U;
    assert(bh_at_tx_start(&c, "AT", NULL, 30U, 3000ULL) ==
           BH_AT_TX_STATUS_OK);
    assert(bh_at_tx_poll(&c, 3001ULL) == BH_AT_TX_STATUS_OK);
    assert(bh_at_tx_state(&c) == BH_AT_TX_STATE_SENDING);
    assert(bh_at_tx_poll(&c, 3030ULL) == BH_AT_TX_STATUS_TIMEOUT);
    assert(bh_at_tx_state(&c) == BH_AT_TX_STATE_NEEDS_RESYNC);
    assert(bh_at_tx_result(&c) == BH_AT_TX_RESULT_TIMEOUT);
    fs.write_blocked = 0U;
    fs.now_ms = 3030ULL;
    recover_resync(&fs, &c, 5U);
    run_transaction(&fs, &c, "AT", NULL, "OK\r\n", 100U);
    assert(bh_at_tx_result(&c) == BH_AT_TX_RESULT_OK);
}

static void test_io_error_and_invalid_arguments(void) {
    fake_serial_t fs;
    fake_reset(&fs);
    bh_at_tx_client_t c;
    bh_at_tx_init(&c, NULL, NULL, NULL, NULL);

    assert(bh_at_tx_start(&c, "AT", NULL, 100U, 1000ULL) ==
           BH_AT_TX_STATUS_INVALID_ARG);
    assert(bh_at_tx_poll(&c, 1000ULL) == BH_AT_TX_STATUS_INVALID_ARG);
    assert(bh_at_tx_cancel(&c) == BH_AT_TX_STATUS_INVALID_ARG);
    assert(bh_at_tx_resync(&c, 1000ULL, 10U) == BH_AT_TX_STATUS_INVALID_ARG);

    bh_at_tx_init(&c, &g_ops, &fs, capture_urc, &fs);
    assert(bh_at_tx_start(NULL, "AT", NULL, 100U, 1000ULL) ==
           BH_AT_TX_STATUS_INVALID_ARG);
    assert(bh_at_tx_start(&c, NULL, NULL, 100U, 1000ULL) ==
           BH_AT_TX_STATUS_INVALID_ARG);
    assert(bh_at_tx_start(&c, "", NULL, 100U, 1000ULL) ==
           BH_AT_TX_STATUS_INVALID_ARG);
    assert(bh_at_tx_start(&c, "AT\r", NULL, 100U, 1000ULL) ==
           BH_AT_TX_STATUS_INVALID_ARG);
    assert(bh_at_tx_start(&c, "AT\x01", NULL, 100U, 1000ULL) ==
           BH_AT_TX_STATUS_INVALID_ARG);
    assert(bh_at_tx_start(&c, "AT", NULL, 0U, 1000ULL) ==
           BH_AT_TX_STATUS_INVALID_ARG);

    char long_cmd[BH_AT_CMD_MAX + 1U];
    memset(long_cmd, 'A', sizeof(long_cmd) - 1U);
    long_cmd[sizeof(long_cmd) - 1U] = '\0';
    assert(bh_at_tx_start(&c, long_cmd, NULL, 100U, 1000ULL) ==
           BH_AT_TX_STATUS_INVALID_ARG);

    char long_prefix[BH_AT_PREFIX_MAX + 1U];
    memset(long_prefix, '+', sizeof(long_prefix) - 1U);
    long_prefix[sizeof(long_prefix) - 1U] = '\0';
    assert(bh_at_tx_start(&c, "AT", long_prefix, 100U, 1000ULL) ==
           BH_AT_TX_STATUS_INVALID_ARG);

    assert(bh_at_tx_state(NULL) == BH_AT_TX_STATE_IDLE);
    assert(bh_at_tx_result(NULL) == BH_AT_TX_RESULT_NONE);
    assert(bh_at_tx_error_code(NULL) == (uint32_t)BH_AT_ERROR_CODE_UNKNOWN);
    assert(bh_at_tx_urc_count(NULL) == 0U);
    assert(bh_at_tx_echo_count(NULL) == 0U);
    uint16_t len = 123U;
    assert(bh_at_tx_response(NULL, &len) == NULL);
    assert(len == 0U);

    /* Transport I/O error fails closed and requires resync. */
    fs.write_blocked = 0U;
    fs.read_chunk = 0U;
    fs.fail_write = 1U;
    assert(bh_at_tx_start(&c, "AT", NULL, 100U, 5000ULL) ==
           BH_AT_TX_STATUS_OK);
    assert(bh_at_tx_poll(&c, 5001ULL) == BH_AT_TX_STATUS_IO);
    assert(bh_at_tx_state(&c) == BH_AT_TX_STATE_NEEDS_RESYNC);
    assert(bh_at_tx_result(&c) == BH_AT_TX_RESULT_IO_ERROR);
    /* quiet_ms must be greater than zero. */
    assert(bh_at_tx_resync(&c, 5002ULL, 0U) ==
           BH_AT_TX_STATUS_INVALID_ARG);
    fs.fail_write = 0U;
    assert(bh_at_tx_cancel(&c) == BH_AT_TX_STATUS_OK);
    recover_resync(&fs, &c, 5U);
    assert(bh_at_tx_resync(&c, fs.now_ms + 100ULL, 5U) ==
           BH_AT_TX_STATUS_INVALID_ARG);

    /* A read error also fails closed. */
    fs.fail_read = 1U;
    assert(bh_at_tx_start(&c, "AT", NULL, 100U, 6000ULL) ==
           BH_AT_TX_STATUS_OK);
    assert(bh_at_tx_poll(&c, 6001ULL) == BH_AT_TX_STATUS_IO);
    assert(bh_at_tx_state(&c) == BH_AT_TX_STATE_NEEDS_RESYNC);
    assert(bh_at_tx_result(&c) == BH_AT_TX_RESULT_IO_ERROR);
    fs.fail_read = 0U;
    recover_resync(&fs, &c, 5U);
}

int main(void) {
    test_fragmented_echo_and_completion();
    test_interleaved_urcs_and_solicited_prefix();
    test_completion_errors();
    test_overflow_malformed_and_recovery();
    test_timeout_and_late_reply_rejection();
    test_cancel_and_blocked_write_timeout();
    test_io_error_and_invalid_arguments();
    printf("AT_TRANSACTION_CLIENT_HOST_TESTS: ALL_PASSED\n");
    return 0;
}
