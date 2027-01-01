#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "modem_status_monitor.h"

#define FAKE_RX_CAP 2048U
#define FAKE_TX_CAP 1024U

typedef struct fake_transport {
    uint8_t rx[FAKE_RX_CAP];
    uint16_t rx_head;
    uint16_t rx_tail;
    char tx[FAKE_TX_CAP];
    uint16_t tx_len;
    uint16_t read_chunk;
    uint16_t write_chunk;
    uint8_t fail_read;
    uint8_t fail_write;
    uint8_t write_blocked;
    uint64_t now_ms;

    const char *script[4];
    uint8_t script_count;
    uint8_t script_index;

    uint32_t updates;
    bh_modem_status_snapshot_t last_update;
} fake_transport_t;

static void fake_reset(fake_transport_t *fs) {
    memset(fs, 0, sizeof(*fs));
    fs->now_ms = 1000ULL;
}

static void fake_rx_clear(fake_transport_t *fs) {
    fs->rx_head = 0U;
    fs->rx_tail = 0U;
}

static void fake_tx_clear(fake_transport_t *fs) {
    fs->tx_len = 0U;
    fs->tx[0] = '\0';
}

static void fake_push_rx(fake_transport_t *fs, const char *s) {
    uint16_t len = (uint16_t)strlen(s);
    assert((uint32_t)fs->rx_tail + (uint32_t)len <= FAKE_RX_CAP);
    for (uint16_t i = 0U; i < len; ++i) {
        fs->rx[fs->rx_tail] = (uint8_t)(unsigned char)s[i];
        fs->rx_tail++;
    }
}

static int32_t fake_write(void *ctx, const uint8_t *data, uint16_t len) {
    fake_transport_t *fs = (fake_transport_t *)ctx;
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
        if (fs->tx[fs->tx_len - 1U] == '\r' &&
            fs->script_index < fs->script_count) {
            const char *resp = fs->script[fs->script_index];
            fs->script_index++;
            if (resp) {
                fake_push_rx(fs, resp);
            }
        }
    }
    fs->tx[fs->tx_len] = '\0';
    return (int32_t)n;
}

static int32_t fake_read(void *ctx, uint8_t *data, uint16_t max_len) {
    fake_transport_t *fs = (fake_transport_t *)ctx;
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

static void on_update(void *ctx, const bh_modem_status_snapshot_t *snapshot) {
    fake_transport_t *fs = (fake_transport_t *)ctx;
    fs->updates++;
    fs->last_update = *snapshot;
}

static const bh_at_tx_ops_t g_ops = {
    .write = fake_write,
    .read = fake_read,
};

static const bh_modem_status_config_t g_cfg = {
    .command_timeout_ms = 100U,
    .resync_quiet_ms = 10U,
};

static void drive_complete(fake_transport_t *fs, bh_modem_status_monitor_t *m) {
    int guard = 0;
    while (bh_modem_status_state(m) != BH_MODEM_STATUS_STATE_COMPLETE &&
           guard < 50000) {
        fs->now_ms += 1ULL;
        bh_at_tx_status_t st = bh_modem_status_poll(m, fs->now_ms);
        assert(st == BH_AT_TX_STATUS_OK);
        guard++;
    }
    assert(bh_modem_status_state(m) == BH_MODEM_STATUS_STATE_COMPLETE);
}

static void run_cycle(fake_transport_t *fs, bh_modem_status_monitor_t *m,
                      const char *rx) {
    const char *markers[4] = {
        "\r\nAT+CPIN?", "\r\nAT+CREG?", "\r\nAT+COPS?", "\r\nAT+CSQ"
    };
    const char *starts[4];
    char segments[4][1024];
    size_t rx_len = strlen(rx);
    for (uint8_t i = 0U; i < 4U; ++i) {
        starts[i] = strstr(rx, markers[i]);
        assert(starts[i] != NULL);
        if (i > 0U) {
            assert(starts[i] > starts[i - 1U]);
        }
    }
    for (uint8_t i = 0U; i < 4U; ++i) {
        size_t start = (size_t)(starts[i] - rx);
        size_t end = (i < 3U) ? (size_t)(starts[i + 1U] - rx) : rx_len;
        size_t seg_len = end - start;
        assert(seg_len < sizeof(segments[i]));
        memcpy(segments[i], rx + start, seg_len);
        segments[i][seg_len] = '\0';
        fs->script[i] = segments[i];
    }
    fs->script_count = 4U;
    fs->script_index = 0U;
    fake_rx_clear(fs);
    fake_tx_clear(fs);
    assert(bh_modem_status_refresh(m, fs->now_ms) == BH_AT_TX_STATUS_OK);
    drive_complete(fs, m);
    fs->script_count = 0U;
    fs->script_index = 0U;
}

static void recover(fake_transport_t *fs, bh_modem_status_monitor_t *m) {
    int guard = 0;
    while (bh_modem_status_state(m) != BH_MODEM_STATUS_STATE_IDLE &&
           guard < 50000) {
        fs->now_ms += 1ULL;
        bh_at_tx_status_t st = bh_modem_status_resync(m, fs->now_ms);
        assert(st == BH_AT_TX_STATUS_OK || st == BH_AT_TX_STATUS_BUSY);
        guard++;
    }
    assert(bh_modem_status_state(m) == BH_MODEM_STATUS_STATE_IDLE);
}

static const char *k_normal_rx =
    "\r\nAT+CPIN?\r\n+CPIN: READY\r\nOK\r\n"
    "\r\nAT+CREG?\r\n+CREG: 0,1\r\nOK\r\n"
    "\r\nAT+COPS?\r\n+COPS: 0,0,\"BharatSim\",7\r\nOK\r\n"
    "\r\nAT+CSQ\r\n+CSQ: 20,99\r\nOK\r\n";

static void setup(fake_transport_t *fs, bh_modem_status_monitor_t *m) {
    fake_reset(fs);
    assert(bh_modem_status_init(m, &g_ops, fs, &g_cfg, on_update, fs) ==
           BH_AT_TX_STATUS_OK);
}

static void test_full_sequence_fragmented(void) {
    fake_transport_t fs;
    bh_modem_status_monitor_t m;
    setup(&fs, &m);
    fs.read_chunk = 1U;
    fs.write_chunk = 3U;

    fake_rx_clear(&fs);
    fake_push_rx(&fs, k_normal_rx);
    assert(bh_modem_status_refresh(&m, fs.now_ms) == BH_AT_TX_STATUS_OK);
    assert(bh_modem_status_state(&m) == BH_MODEM_STATUS_STATE_ACTIVE);
    assert(bh_modem_status_refresh(&m, fs.now_ms) == BH_AT_TX_STATUS_BUSY);
    drive_complete(&fs, &m);

    assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_OK);
    assert(bh_modem_status_refresh_count(&m) == 1U);
    assert(bh_modem_status_failed_mask(&m) == 0U);
    assert(bh_modem_status_last_error_step(&m) == 0xFFU);
    assert(fs.updates == 1U);
    assert(fs.last_update.valid_mask ==
           (BH_MODEM_STATUS_VALID_SIM | BH_MODEM_STATUS_VALID_REG |
            BH_MODEM_STATUS_VALID_OPERATOR | BH_MODEM_STATUS_VALID_SIGNAL));

    const bh_modem_status_snapshot_t *s = bh_modem_status_snapshot(&m);
    assert(s != NULL);
    assert(s->sim_state == BH_SIM_STATE_READY);
    assert(s->reg_state == BH_REG_STATE_HOME);
    assert(s->rat == BH_RAT_LTE);
    assert(s->mcc == 0U);
    assert(s->mnc == 0U);
    assert(strcmp(s->operator_name, "BharatSim") == 0);
    assert(s->rssi_dbm == -73);
    assert(s->signal_bars == 4U);
    assert(s->ber == 99U);
    assert(strcmp(fs.tx,
                  "AT+CPIN?\rAT+CREG?\rAT+COPS?\rAT+CSQ\r") == 0);
}

static void test_sim_states_and_cme(void) {
    fake_transport_t fs;
    bh_modem_status_monitor_t m;
    setup(&fs, &m);

    const char *rest =
        "\r\nAT+CREG?\r\n+CREG: 0,1\r\nOK\r\n"
        "\r\nAT+COPS?\r\n+COPS: 0,2,\"405854\",7\r\nOK\r\n"
        "\r\nAT+CSQ\r\n+CSQ: 15,0\r\nOK\r\n";

    const char *cases[] = {
        "+CPIN: SIM PIN",
        "+CPIN: SIM PUK",
        "+CPIN: NOT INSERTED",
        "+CPIN: NOT READY",
        "+CPIN: PH-SIM PIN",
        "+CPIN: SIM PUK2"
    };
    bh_sim_state_t expected[] = {
        BH_SIM_STATE_PIN_REQUIRED,
        BH_SIM_STATE_PUK_REQUIRED,
        BH_SIM_STATE_ABSENT,
        BH_SIM_STATE_INSERTED,
        BH_SIM_STATE_PIN_REQUIRED,
        BH_SIM_STATE_PUK_REQUIRED
    };

    for (uint32_t i = 0U; i < (uint32_t)(sizeof(cases) / sizeof(cases[0])); ++i) {
        char rx[1024];
        snprintf(rx, sizeof(rx),
                 "\r\nAT+CPIN?\r\n%s\r\nOK\r\n%s", cases[i], rest);
        run_cycle(&fs, &m, rx);
        assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_OK);
        assert(bh_modem_status_snapshot(&m)->sim_state == expected[i]);
        assert((bh_modem_status_snapshot(&m)->valid_mask &
                BH_MODEM_STATUS_VALID_SIM) != 0U);
    }

    run_cycle(&fs, &m,
              "\r\nAT+CPIN?\r\n+CME ERROR: 10\r\n"
              "\r\nAT+CREG?\r\n+CREG: 0,1\r\nOK\r\n"
              "\r\nAT+COPS?\r\n+COPS: 0\r\nOK\r\n"
              "\r\nAT+CSQ\r\n+CSQ: 20,0\r\nOK\r\n");
    assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_OK);
    assert(bh_modem_status_snapshot(&m)->sim_state == BH_SIM_STATE_ABSENT);
    assert(bh_modem_status_last_error_step(&m) == 0xFFU);

    run_cycle(&fs, &m,
              "\r\nAT+CPIN?\r\n+CME ERROR: 11\r\n"
              "\r\nAT+CREG?\r\n+CREG: 0,1\r\nOK\r\n"
              "\r\nAT+COPS?\r\n+COPS: 0\r\nOK\r\n"
              "\r\nAT+CSQ\r\n+CSQ: 20,0\r\nOK\r\n");
    assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_OK);
    assert(bh_modem_status_snapshot(&m)->sim_state == BH_SIM_STATE_PIN_REQUIRED);

    /* Unmapped CME error fails only the SIM component. */
    run_cycle(&fs, &m,
              "\r\nAT+CPIN?\r\n+CME ERROR: 100\r\n"
              "\r\nAT+CREG?\r\n+CREG: 0,1\r\nOK\r\n"
              "\r\nAT+COPS?\r\n+COPS: 0\r\nOK\r\n"
              "\r\nAT+CSQ\r\n+CSQ: 20,0\r\nOK\r\n");
    assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_PARTIAL);
    assert(bh_modem_status_failed_mask(&m) == 0x01U);
    assert(bh_modem_status_last_error_step(&m) == 0U);
    assert(bh_modem_status_last_error_code(&m) == 100U);
    assert((bh_modem_status_snapshot(&m)->valid_mask &
            BH_MODEM_STATUS_VALID_SIM) == 0U);
    assert((bh_modem_status_snapshot(&m)->valid_mask &
            BH_MODEM_STATUS_VALID_SIGNAL) != 0U);
}

static void test_registration_and_operator(void) {
    fake_transport_t fs;
    bh_modem_status_monitor_t m;
    setup(&fs, &m);

    const char *prefix_rest =
        "\r\nAT+CPIN?\r\n+CPIN: READY\r\nOK\r\n";
    const char *tail =
        "\r\nAT+COPS?\r\n+COPS: 0,0,\"BharatSim\",7\r\nOK\r\n"
        "\r\nAT+CSQ\r\n+CSQ: 20,0\r\nOK\r\n";
    const char *creg[] = {
        "\r\nAT+CREG?\r\n+CREG: 0,0\r\nOK\r\n",
        "\r\nAT+CREG?\r\n+CREG: 0,1\r\nOK\r\n",
        "\r\nAT+CREG?\r\n+CREG: 0,2\r\nOK\r\n",
        "\r\nAT+CREG?\r\n+CREG: 0,3\r\nOK\r\n",
        "\r\nAT+CREG?\r\n+CREG: 0,4\r\nOK\r\n",
        "\r\nAT+CREG?\r\n+CREG: 0,5\r\nOK\r\n"
    };
    bh_reg_state_t expected[] = {
        BH_REG_STATE_NOT_REGISTERED,
        BH_REG_STATE_HOME,
        BH_REG_STATE_SEARCHING,
        BH_REG_STATE_DENIED,
        BH_REG_STATE_NOT_REGISTERED,
        BH_REG_STATE_ROAMING
    };
    for (uint32_t i = 0U; i < 6U; ++i) {
        char rx[1024];
        snprintf(rx, sizeof(rx), "%s%s%s", prefix_rest, creg[i], tail);
        run_cycle(&fs, &m, rx);
        assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_OK);
        assert(bh_modem_status_snapshot(&m)->reg_state == expected[i]);
    }

    /* CREG AcT field maps when COPS has no AcT. */
    run_cycle(&fs, &m,
              "\r\nAT+CPIN?\r\n+CPIN: READY\r\nOK\r\n"
              "\r\nAT+CREG?\r\n+CREG: 0,2,\"0001\",\"0002\",2\r\nOK\r\n"
              "\r\nAT+COPS?\r\n+COPS: 0\r\nOK\r\n"
              "\r\nAT+CSQ\r\n+CSQ: 20,0\r\nOK\r\n");
    assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_OK);
    assert(bh_modem_status_snapshot(&m)->reg_state == BH_REG_STATE_SEARCHING);
    assert(bh_modem_status_snapshot(&m)->rat == BH_RAT_UMTS);
    assert(bh_modem_status_snapshot(&m)->operator_name[0] == '\0');
    assert(bh_modem_status_snapshot(&m)->mcc == 0U);

    /* Numeric operator format with 6 digits: MCC 405, MNC 854. */
    run_cycle(&fs, &m, k_normal_rx);
    assert(bh_modem_status_snapshot(&m)->mcc == 0U);
    assert(bh_modem_status_snapshot(&m)->mnc == 0U);
    run_cycle(&fs, &m,
              "\r\nAT+CPIN?\r\n+CPIN: READY\r\nOK\r\n"
              "\r\nAT+CREG?\r\n+CREG: 0,5\r\nOK\r\n"
              "\r\nAT+COPS?\r\n+COPS: 0,2,\"405854\",7\r\nOK\r\n"
              "\r\nAT+CSQ\r\n+CSQ: 31,7\r\nOK\r\n");
    assert(bh_modem_status_snapshot(&m)->reg_state == BH_REG_STATE_ROAMING);
    assert(bh_modem_status_snapshot(&m)->rat == BH_RAT_LTE);
    assert(bh_modem_status_snapshot(&m)->mcc == 405U);
    assert(bh_modem_status_snapshot(&m)->mnc == 854U);
    assert(bh_modem_status_snapshot(&m)->operator_name[0] == '\0');
    assert(bh_modem_status_snapshot(&m)->rssi_dbm == -51);
    assert(bh_modem_status_snapshot(&m)->signal_bars == 4U);
    assert(bh_modem_status_snapshot(&m)->ber == 7U);

    /* 5-digit numeric format and short name format. */
    run_cycle(&fs, &m,
              "\r\nAT+CPIN?\r\n+CPIN: READY\r\nOK\r\n"
              "\r\nAT+CREG?\r\n+CREG: 0,1\r\nOK\r\n"
              "\r\nAT+COPS?\r\n+COPS: 0,2,\"40505\",11\r\nOK\r\n"
              "\r\nAT+CSQ\r\n+CSQ: 0,99\r\nOK\r\n");
    assert(bh_modem_status_snapshot(&m)->mcc == 405U);
    assert(bh_modem_status_snapshot(&m)->mnc == 5U);
    assert(bh_modem_status_snapshot(&m)->rat == BH_RAT_NR_5G);
    assert(bh_modem_status_snapshot(&m)->rssi_dbm == -113);
    assert(bh_modem_status_snapshot(&m)->signal_bars == 0U);
    assert(bh_modem_status_snapshot(&m)->ber == 99U);

    /* Long operator name is bounded and NUL terminated. */
    char long_rx[1024];
    snprintf(long_rx, sizeof(long_rx),
             "\r\nAT+CPIN?\r\n+CPIN: READY\r\nOK\r\n"
             "\r\nAT+CREG?\r\n+CREG: 0,1\r\nOK\r\n"
             "\r\nAT+COPS?\r\n+COPS: 0,1,\""
             "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789\",0\r\nOK\r\n"
             "\r\nAT+CSQ\r\n+CSQ: 20,0\r\nOK\r\n");
    run_cycle(&fs, &m, long_rx);
    assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_OK);
    assert(strlen(bh_modem_status_snapshot(&m)->operator_name) ==
           (size_t)(BH_TEL_MAX_OP_LEN - 1U));
    assert(strncmp(bh_modem_status_snapshot(&m)->operator_name,
                   "ABCDEFGHIJKLMNOPQRSTUVWXYZ01234", BH_TEL_MAX_OP_LEN - 1U) == 0);
    assert(bh_modem_status_snapshot(&m)->rat == BH_RAT_GSM);

    /* malformed 4-digit numeric operator fails only operator component. */
    run_cycle(&fs, &m,
              "\r\nAT+CPIN?\r\n+CPIN: READY\r\nOK\r\n"
              "\r\nAT+CREG?\r\n+CREG: 0,1\r\nOK\r\n"
              "\r\nAT+COPS?\r\n+COPS: 0,2,\"4050\",7\r\nOK\r\n"
              "\r\nAT+CSQ\r\n+CSQ: 20,0\r\nOK\r\n");
    assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_PARTIAL);
    assert(bh_modem_status_failed_mask(&m) ==
           (uint8_t)(1U << 2));
    assert((bh_modem_status_snapshot(&m)->valid_mask &
            BH_MODEM_STATUS_VALID_OPERATOR) == 0U);
}

static void test_signal_ranges(void) {
    fake_transport_t fs;
    bh_modem_status_monitor_t m;
    setup(&fs, &m);

    const uint32_t rssi_vals[] = {0U, 1U, 9U, 10U, 14U, 15U, 19U, 20U, 31U, 99U};
    const int32_t dbm_vals[] = {-113, -111, -95, -93, -85, -83, -75, -73, -51,
                                BH_MODEM_STATUS_UNKNOWN_DBM};
    const uint8_t bar_vals[] = {0U, 1U, 1U, 2U, 2U, 3U, 3U, 4U, 4U, 0U};

    for (uint32_t i = 0U; i < 10U; ++i) {
        char rx[1024];
        snprintf(rx, sizeof(rx),
                 "\r\nAT+CPIN?\r\n+CPIN: READY\r\nOK\r\n"
                 "\r\nAT+CREG?\r\n+CREG: 0,1\r\nOK\r\n"
                 "\r\nAT+COPS?\r\n+COPS: 0,0,\"BharatSim\",7\r\nOK\r\n"
                 "\r\nAT+CSQ\r\n+CSQ: %u,99\r\nOK\r\n", rssi_vals[i]);
        run_cycle(&fs, &m, rx);
        assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_OK);
        assert(bh_modem_status_snapshot(&m)->rssi_dbm == dbm_vals[i]);
        assert(bh_modem_status_snapshot(&m)->signal_bars == bar_vals[i]);
        assert(bh_modem_status_snapshot(&m)->ber == 99U);
    }

    /* Invalid RSSI and BER values fail only the signal component. */
    run_cycle(&fs, &m,
              "\r\nAT+CPIN?\r\n+CPIN: READY\r\nOK\r\n"
              "\r\nAT+CREG?\r\n+CREG: 0,1\r\nOK\r\n"
              "\r\nAT+COPS?\r\n+COPS: 0\r\nOK\r\n"
              "\r\nAT+CSQ\r\n+CSQ: 32,0\r\nOK\r\n");
    assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_PARTIAL);
    assert(bh_modem_status_failed_mask(&m) == (uint8_t)(1U << 3));
    run_cycle(&fs, &m,
              "\r\nAT+CPIN?\r\n+CPIN: READY\r\nOK\r\n"
              "\r\nAT+CREG?\r\n+CREG: 0,1\r\nOK\r\n"
              "\r\nAT+COPS?\r\n+COPS: 0\r\nOK\r\n"
              "\r\nAT+CSQ\r\n+CSQ: 20,8\r\nOK\r\n");
    assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_PARTIAL);
}

static void test_urcs_and_ambiguity(void) {
    fake_transport_t fs;
    bh_modem_status_monitor_t m;
    setup(&fs, &m);
    fs.read_chunk = 2U;

    /* URCs interleave with query responses. A one-field +CREG URC stored as
     * response text does not override the query result. */
    run_cycle(&fs, &m,
              "\r\nAT+CPIN?\r\n"
              "+CMTI: \"SM\",3\r\n"
              "+CSQ: 20,0\r\n"
              "+CPIN: READY\r\n"
              "OK\r\n"
              "\r\nAT+CREG?\r\n"
              "+CREG: 5\r\n"
              "+CREG: 0,2\r\n"
              "OK\r\n"
              "\r\nAT+COPS?\r\n"
              "+CREG: 1\r\n"
              "+COPS: 0,0,\"BharatSim\",7\r\n"
              "OK\r\n"
              "\r\nAT+CSQ\r\n"
              "+CSQ: 20,0\r\n"
              "OK\r\n");
    assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_OK);
    const bh_modem_status_snapshot_t *s = bh_modem_status_snapshot(&m);
    assert(s->reg_state == BH_REG_STATE_HOME);
    assert(s->sim_state == BH_SIM_STATE_READY);
    assert(s->urc_updates >= 2U);
    assert(fs.updates >= 3U);
    assert(fs.last_update.valid_mask == 0x0FU);

    uint32_t before = s->urc_updates;
    uint32_t prev_updates = fs.updates;

    /* A late URC after completion is delivered while polling COMPLETE. */
    fake_rx_clear(&fs);
    fake_push_rx(&fs, "\r\n+CREG: 5\r\n+CGREG: 2\r\n+CEREG: 1\r\n");
    while (fs.rx_head != fs.rx_tail) {
        fs.now_ms += 1ULL;
        assert(bh_modem_status_poll(&m, fs.now_ms) == BH_AT_TX_STATUS_OK);
    }
    s = bh_modem_status_snapshot(&m);
    assert(s->urc_updates == before + 3U);
    assert(fs.updates == prev_updates + 3U);
    assert(s->reg_state == BH_REG_STATE_HOME);
    assert(bh_modem_status_state(&m) == BH_MODEM_STATUS_STATE_COMPLETE);

    /* CPIN URC updates SIM readiness outside a CPIN query. */
    before = s->urc_updates;
    fake_rx_clear(&fs);
    fake_push_rx(&fs, "+CPIN: SIM PIN\r\n");
    while (fs.rx_head != fs.rx_tail) {
        fs.now_ms += 1ULL;
        assert(bh_modem_status_poll(&m, fs.now_ms) == BH_AT_TX_STATUS_OK);
    }
    s = bh_modem_status_snapshot(&m);
    assert(s->sim_state == BH_SIM_STATE_PIN_REQUIRED);
    assert(s->urc_updates == before + 1U);
}

static void test_partial_failures(void) {
    fake_transport_t fs;
    bh_modem_status_monitor_t m;
    setup(&fs, &m);

    /* OK without the expected payload fails only that component. */
    run_cycle(&fs, &m,
              "\r\nAT+CPIN?\r\nOK\r\n"
              "\r\nAT+CREG?\r\nOK\r\n"
              "\r\nAT+COPS?\r\nOK\r\n"
              "\r\nAT+CSQ\r\nOK\r\n");
    assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_PARTIAL);
    assert(bh_modem_status_failed_mask(&m) == 0x0FU);
    assert(bh_modem_status_snapshot(&m)->valid_mask == 0U);

    /* ERROR on CREG and malformed CSQ leave the other components valid. */
    run_cycle(&fs, &m,
              "\r\nAT+CPIN?\r\n+CPIN: READY\r\nOK\r\n"
              "\r\nAT+CREG?\r\nERROR\r\n"
              "\r\nAT+COPS?\r\n+COPS: 0,0,\"BharatSim\",7\r\nOK\r\n"
              "\r\nAT+CSQ\r\n+CSQ: 20\r\nOK\r\n");
    assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_PARTIAL);
    assert(bh_modem_status_failed_mask(&m) ==
           (uint8_t)((1U << 1) | (1U << 3)));
    assert(bh_modem_status_last_error_step(&m) == 3U);
    assert(bh_modem_status_last_error_code(&m) ==
           (uint32_t)BH_AT_ERROR_CODE_UNKNOWN);
    assert((bh_modem_status_snapshot(&m)->valid_mask &
            BH_MODEM_STATUS_VALID_REG) == 0U);
    assert((bh_modem_status_snapshot(&m)->valid_mask &
            BH_MODEM_STATUS_VALID_OPERATOR) != 0U);
}

static void test_timeout_late_reply_and_resync(void) {
    fake_transport_t fs;
    bh_modem_status_monitor_t m;
    setup(&fs, &m);

    fake_rx_clear(&fs);
    fake_tx_clear(&fs);
    fake_push_rx(&fs, "\r\nAT+CPIN?\r\n+CPIN: READY\r\nOK\r\n");
    assert(bh_modem_status_refresh(&m, 1000ULL) == BH_AT_TX_STATUS_OK);

    bh_at_tx_status_t st = BH_AT_TX_STATUS_OK;
    int guard = 0;
    while (bh_modem_status_state(&m) != BH_MODEM_STATUS_STATE_NEEDS_RESYNC &&
           guard < 10000) {
        fs.now_ms += 5ULL;
        st = bh_modem_status_poll(&m, fs.now_ms);
        if (bh_modem_status_state(&m) != BH_MODEM_STATUS_STATE_NEEDS_RESYNC) {
            assert(st == BH_AT_TX_STATUS_OK);
        }
        guard++;
    }
    assert(st == BH_AT_TX_STATUS_TIMEOUT);
    assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_TIMEOUT);
    assert(bh_modem_status_last_error_step(&m) == 1U);
    assert(bh_modem_status_refresh(&m, fs.now_ms) == BH_AT_TX_STATUS_BUSY);
    assert(bh_modem_status_poll(&m, fs.now_ms) == BH_AT_TX_STATUS_BUSY);

    /* Late reply arrives during recovery and must be discarded. */
    fake_push_rx(&fs, "\r\n+CREG: 0,1\r\nOK\r\n");
    assert(bh_modem_status_resync(&m, fs.now_ms) == BH_AT_TX_STATUS_BUSY);
    assert(fs.rx_head == fs.rx_tail);
    assert(bh_modem_status_state(&m) == BH_MODEM_STATUS_STATE_RESYNCING);
    assert(bh_modem_status_refresh(&m, fs.now_ms) == BH_AT_TX_STATUS_BUSY);
    fs.now_ms += 10ULL;
    assert(bh_modem_status_resync(&m, fs.now_ms) == BH_AT_TX_STATUS_OK);
    assert(bh_modem_status_state(&m) == BH_MODEM_STATUS_STATE_IDLE);

    run_cycle(&fs, &m, k_normal_rx);
    assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_OK);
    assert(bh_modem_status_snapshot(&m)->reg_state == BH_REG_STATE_HOME);
}

static void test_cancel_recovery_and_io_errors(void) {
    fake_transport_t fs;
    bh_modem_status_monitor_t m;
    setup(&fs, &m);

    /* Cancel while waiting for the first response. */
    fake_rx_clear(&fs);
    fake_push_rx(&fs, "\r\nAT+CPIN?\r\n+CPIN: RE");
    assert(bh_modem_status_refresh(&m, 2000ULL) == BH_AT_TX_STATUS_OK);
    assert(bh_modem_status_poll(&m, 2001ULL) == BH_AT_TX_STATUS_OK);
    assert(bh_modem_status_cancel(&m) == BH_AT_TX_STATUS_OK);
    assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_CANCELLED);
    assert(bh_modem_status_state(&m) == BH_MODEM_STATUS_STATE_NEEDS_RESYNC);
    assert(bh_modem_status_cancel(&m) == BH_AT_TX_STATUS_OK);
    fs.now_ms = 2002ULL;
    recover(&fs, &m);
    run_cycle(&fs, &m, k_normal_rx);
    assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_OK);

    /* Parser overflow fails closed and recovers. */
    char big[200];
    memset(big, 'A', sizeof(big) - 1U);
    big[sizeof(big) - 1U] = '\0';
    fake_rx_clear(&fs);
    fake_push_rx(&fs, big);
    fake_push_rx(&fs, "\r\nOK\r\n");
    assert(bh_modem_status_refresh(&m, 3000ULL) == BH_AT_TX_STATUS_OK);
    bh_at_tx_status_t st = BH_AT_TX_STATUS_OK;
    int guard = 0;
    while (bh_modem_status_state(&m) != BH_MODEM_STATUS_STATE_NEEDS_RESYNC &&
           guard < 1000) {
        fs.now_ms += 1ULL;
        st = bh_modem_status_poll(&m, fs.now_ms);
        guard++;
    }
    assert(st == BH_AT_TX_STATUS_OVERFLOW);
    assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_OVERFLOW);
    assert(bh_modem_status_last_error_step(&m) == 0U);
    recover(&fs, &m);

    /* Malformed control byte fails closed and recovers. */
    fake_rx_clear(&fs);
    fake_push_rx(&fs, "O\x01K\r\nOK\r\n");
    assert(bh_modem_status_refresh(&m, 4000ULL) == BH_AT_TX_STATUS_OK);
    st = BH_AT_TX_STATUS_OK;
    guard = 0;
    while (bh_modem_status_state(&m) != BH_MODEM_STATUS_STATE_NEEDS_RESYNC &&
           guard < 1000) {
        fs.now_ms += 1ULL;
        st = bh_modem_status_poll(&m, fs.now_ms);
        guard++;
    }
    assert(st == BH_AT_TX_STATUS_MALFORMED);
    assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_MALFORMED);
    recover(&fs, &m);

    /* Response buffer overflow fails closed and recovers. */
    char line[100];
    memset(line, 'B', sizeof(line) - 1U);
    line[sizeof(line) - 1U] = '\0';
    fake_rx_clear(&fs);
    for (int i = 0; i < 3; ++i) {
        fake_push_rx(&fs, line);
        fake_push_rx(&fs, "\r\n");
    }
    fake_push_rx(&fs, "OK\r\n");
    assert(bh_modem_status_refresh(&m, 5000ULL) == BH_AT_TX_STATUS_OK);
    st = BH_AT_TX_STATUS_OK;
    guard = 0;
    while (bh_modem_status_state(&m) != BH_MODEM_STATUS_STATE_NEEDS_RESYNC &&
           guard < 1000) {
        fs.now_ms += 1ULL;
        st = bh_modem_status_poll(&m, fs.now_ms);
        guard++;
    }
    assert(st == BH_AT_TX_STATUS_RESPONSE_OVERFLOW);
    assert(bh_modem_status_result(&m) ==
           BH_MODEM_STATUS_RESULT_RESPONSE_OVERFLOW);
    recover(&fs, &m);

    /* Transport write error fails closed. */
    fs.fail_write = 1U;
    fake_rx_clear(&fs);
    assert(bh_modem_status_refresh(&m, 6000ULL) == BH_AT_TX_STATUS_OK);
    assert(bh_modem_status_poll(&m, 6001ULL) == BH_AT_TX_STATUS_IO);
    assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_IO_ERROR);
    fs.fail_write = 0U;
    fs.now_ms = 6001ULL;
    recover(&fs, &m);

    /* Read error while draining late URCs enters recovery. */
    run_cycle(&fs, &m, k_normal_rx);
    assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_OK);
    fs.fail_read = 1U;
    fs.now_ms += 1ULL;
    assert(bh_modem_status_poll(&m, fs.now_ms) == BH_AT_TX_STATUS_IO);
    assert(bh_modem_status_state(&m) == BH_MODEM_STATUS_STATE_NEEDS_RESYNC);
    assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_IO_ERROR);
    fs.fail_read = 0U;
    recover(&fs, &m);

    run_cycle(&fs, &m, k_normal_rx);
    assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_OK);
}

static void test_repeated_and_invalid_arguments(void) {
    fake_transport_t fs;
    bh_modem_status_monitor_t m;

    /* Invalid initialization cases. */
    bh_modem_status_config_t bad_cfg = {.command_timeout_ms = 0U,
                                        .resync_quiet_ms = 10U};
    fake_reset(&fs);
    assert(bh_modem_status_init(NULL, &g_ops, &fs, &g_cfg, NULL, NULL) ==
           BH_AT_TX_STATUS_INVALID_ARG);
    assert(bh_modem_status_init(&m, NULL, &fs, &g_cfg, NULL, NULL) ==
           BH_AT_TX_STATUS_INVALID_ARG);
    assert(bh_modem_status_init(&m, &g_ops, &fs, NULL, NULL, NULL) ==
           BH_AT_TX_STATUS_INVALID_ARG);
    assert(bh_modem_status_init(&m, &g_ops, &fs, &bad_cfg, NULL, NULL) ==
           BH_AT_TX_STATUS_INVALID_ARG);
    bad_cfg.command_timeout_ms = 10U;
    bad_cfg.resync_quiet_ms = 0U;
    assert(bh_modem_status_init(&m, &g_ops, &fs, &bad_cfg, NULL, NULL) ==
           BH_AT_TX_STATUS_INVALID_ARG);

    assert(bh_modem_status_refresh(NULL, 1000ULL) ==
           BH_AT_TX_STATUS_INVALID_ARG);
    assert(bh_modem_status_poll(NULL, 1000ULL) ==
           BH_AT_TX_STATUS_INVALID_ARG);
    assert(bh_modem_status_cancel(NULL) == BH_AT_TX_STATUS_INVALID_ARG);
    assert(bh_modem_status_resync(NULL, 1000ULL) ==
           BH_AT_TX_STATUS_INVALID_ARG);
    assert(bh_modem_status_state(NULL) == BH_MODEM_STATUS_STATE_IDLE);
    assert(bh_modem_status_result(NULL) == BH_MODEM_STATUS_RESULT_NONE);
    assert(bh_modem_status_snapshot(NULL) == NULL);
    assert(bh_modem_status_refresh_count(NULL) == 0U);
    assert(bh_modem_status_failed_mask(NULL) == 0U);
    assert(bh_modem_status_last_error_step(NULL) == 0xFFU);
    assert(bh_modem_status_last_error_code(NULL) ==
           (uint32_t)BH_AT_ERROR_CODE_UNKNOWN);

    setup(&fs, &m);
    assert(bh_modem_status_poll(&m, 1000ULL) == BH_AT_TX_STATUS_INVALID_ARG);
    assert(bh_modem_status_cancel(&m) == BH_AT_TX_STATUS_INVALID_ARG);
    assert(bh_modem_status_resync(&m, 1000ULL) ==
           BH_AT_TX_STATUS_INVALID_ARG);
    assert(bh_modem_status_refresh_count(&m) == 0U);
    assert(bh_modem_status_snapshot(&m)->sim_state == BH_SIM_STATE_ABSENT);
    assert(bh_modem_status_snapshot(&m)->rssi_dbm ==
           BH_MODEM_STATUS_UNKNOWN_DBM);
    assert(bh_modem_status_snapshot(&m)->ber == BH_MODEM_STATUS_UNKNOWN_BER);

    /* Repeated cycles preserve cumulative URC count and increment refreshes. */
    for (int i = 0; i < 3; ++i) {
        run_cycle(&fs, &m, k_normal_rx);
        assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_OK);
    }
    assert(bh_modem_status_refresh_count(&m) == 3U);
    assert(fs.updates == 3U);
    assert(strcmp(fs.tx, "AT+CPIN?\rAT+CREG?\rAT+COPS?\rAT+CSQ\r") == 0);

    /* Blocked write reaches the configured deadline, then recovers. */
    fs.write_blocked = 1U;
    fake_rx_clear(&fs);
    assert(bh_modem_status_refresh(&m, 7000ULL) == BH_AT_TX_STATUS_OK);
    assert(bh_modem_status_poll(&m, 7001ULL) == BH_AT_TX_STATUS_OK);
    assert(bh_modem_status_state(&m) == BH_MODEM_STATUS_STATE_ACTIVE);
    assert(bh_modem_status_poll(&m, 7100ULL) == BH_AT_TX_STATUS_TIMEOUT);
    assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_TIMEOUT);
    fs.write_blocked = 0U;
    fs.now_ms = 7100ULL;
    recover(&fs, &m);
    run_cycle(&fs, &m, k_normal_rx);
    assert(bh_modem_status_result(&m) == BH_MODEM_STATUS_RESULT_OK);
}

int main(void) {
    test_full_sequence_fragmented();
    test_sim_states_and_cme();
    test_registration_and_operator();
    test_signal_ranges();
    test_urcs_and_ambiguity();
    test_partial_failures();
    test_timeout_late_reply_and_resync();
    test_cancel_recovery_and_io_errors();
    test_repeated_and_invalid_arguments();
    printf("MODEM_STATUS_MONITOR_HOST_TESTS: ALL_PASSED\n");
    return 0;
}
