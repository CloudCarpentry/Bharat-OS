#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 600
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "bharat/stacks/modbus/energy_monitor.h"
#include "modbus_meter_serial_server_posix.h"
#include "modbus_serial_posix.h"

typedef struct {
    bh_modbus_meter_sim_t sim;
    bh_modbus_serial_meter_server_t server;
    atomic_bool stop;
    pthread_t thread;
    bool thread_started;
    bh_modbus_serial_posix_t serial;
    bh_modbus_transport_t tr;
    bh_energy_monitor_t mon;
    bh_modbus_rtu_config_t rtu;
} serial_env_t;

static void sleep_ms(uint64_t ms) {
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000u);
    ts.tv_nsec = (long)((ms % 1000u) * 1000000u);
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

static void *serial_server_thread(void *arg) {
    serial_env_t *env = (serial_env_t *)arg;
    bh_modbus_serial_meter_server_run(&env->server, &env->stop);
    return NULL;
}

static void env_start(serial_env_t *env,
                      uint32_t baud,
                      bh_modbus_rtu_parity_t parity,
                      uint8_t stop_bits,
                      bh_modbus_serial_fault_t fault,
                      uint32_t fault_at_request,
                      uint64_t fault_delay_ns,
                      size_t truncate_bytes,
                      size_t chunk_size,
                      uint64_t timeout_ns,
                      uint64_t stale_timeout_ns,
                      uint8_t unit_id) {
    memset(env, 0, sizeof(*env));
    bh_modbus_meter_sim_init(&env->sim, 2310u, 5000u, 4998u, 285);

    bh_modbus_serial_server_config_t scfg;
    memset(&scfg, 0, sizeof(scfg));
    scfg.rtu.baud_rate = baud;
    scfg.rtu.parity = parity;
    scfg.rtu.stop_bits = stop_bits;
    scfg.unit_id = 1u;
    scfg.fault = fault;
    scfg.fault_at_request = fault_at_request;
    scfg.fault_delay_ns = fault_delay_ns;
    scfg.truncate_bytes = truncate_bytes;
    scfg.chunk_size = chunk_size;
    assert(bh_modbus_serial_meter_server_init(&env->server, &scfg, &env->sim) == BH_MODBUS_OK);
    const char *slave = bh_modbus_serial_meter_server_slave_path(&env->server);
    assert(slave && slave[0] == '/');

    atomic_init(&env->stop, false);
    assert(pthread_create(&env->thread, NULL, serial_server_thread, env) == 0);
    env->thread_started = true;

    env->rtu.baud_rate = baud;
    env->rtu.parity = parity;
    env->rtu.stop_bits = stop_bits;

    bh_modbus_serial_config_t ccfg;
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.device_path = slave;
    ccfg.rtu = env->rtu;
    ccfg.default_io_timeout_ns = timeout_ns;
    ccfg.max_open_attempts = 2u;
    ccfg.reopen_delay_ns = 2000000ULL;
    assert(bh_modbus_serial_posix_init(&env->serial, &ccfg) == BH_MODBUS_OK);
    bh_modbus_serial_posix_fill_transport(&env->serial, &env->tr);

    bh_energy_monitor_config_t mcfg;
    memset(&mcfg, 0, sizeof(mcfg));
    mcfg.unit_id = unit_id;
    mcfg.poll_interval_ns = 100000000ULL;
    mcfg.stale_timeout_ns = stale_timeout_ns;
    mcfg.timeout_ns = timeout_ns;
    assert(bh_energy_monitor_init_ex(&env->mon, &mcfg, BH_ENERGY_TRANSPORT_RTU,
                                     &env->rtu, &env->tr) == BH_MODBUS_OK);
}

static void env_stop(serial_env_t *env) {
    atomic_store(&env->stop, true);
    if (env->thread_started) {
        assert(pthread_join(env->thread, NULL) == 0);
        env->thread_started = false;
    }
    bh_modbus_serial_posix_close(&env->serial);
    bh_modbus_serial_meter_server_close(&env->server);
}

static void test_serial_config_validation(void) {
    bh_modbus_serial_posix_t ctx;
    bh_modbus_serial_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    assert(bh_modbus_serial_posix_init(NULL, &cfg) == BH_MODBUS_ERR_INVALID_ARG);
    assert(bh_modbus_serial_posix_init(&ctx, NULL) == BH_MODBUS_ERR_INVALID_ARG);
    cfg.device_path = "";
    assert(bh_modbus_serial_posix_init(&ctx, &cfg) == BH_MODBUS_ERR_INVALID_ARG);
    cfg.device_path = "/dev/null";
    cfg.rtu = (bh_modbus_rtu_config_t){0u, BH_MODBUS_PARITY_NONE, 1u};
    assert(bh_modbus_serial_posix_init(&ctx, &cfg) == BH_MODBUS_ERR_INVALID_ARG);
    cfg.rtu = (bh_modbus_rtu_config_t){9600u, BH_MODBUS_PARITY_NONE, 3u};
    assert(bh_modbus_serial_posix_init(&ctx, &cfg) == BH_MODBUS_ERR_INVALID_ARG);
    cfg.rtu = (bh_modbus_rtu_config_t){9600u, BH_MODBUS_PARITY_NONE, 1u};
    assert(bh_modbus_serial_posix_init(&ctx, &cfg) == BH_MODBUS_OK);
    assert(!bh_modbus_serial_posix_is_open(&ctx));
    assert(strcmp(bh_modbus_serial_posix_error_name(BH_MODBUS_SERIAL_ERR_TIMEOUT), "TIMEOUT") == 0);
    bh_modbus_serial_posix_close(&ctx);

    /* Nonexistent device: bounded open attempts, explicit OPEN error. */
    cfg.device_path = "/dev/bharat-modbus-does-not-exist";
    cfg.max_open_attempts = 2u;
    cfg.reopen_delay_ns = 1000000ULL;
    assert(bh_modbus_serial_posix_init(&ctx, &cfg) == BH_MODBUS_OK);
    bh_modbus_transport_t tr;
    bh_modbus_serial_posix_fill_transport(&ctx, &tr);
    const uint8_t req[4] = {1, 4, 0, 0};
    const uint64_t deadline = bh_modbus_serial_posix_now_ns() + 50000000ULL;
    assert(tr.send_deadline(tr.ctx, req, sizeof(req), deadline) != 0);
    assert(bh_modbus_serial_posix_last_error(&ctx) == BH_MODBUS_SERIAL_ERR_OPEN);
    assert(ctx.open_attempts == 2u);
    bh_modbus_serial_posix_close(&ctx);
}

static void test_pty_serial_meter_valid_and_chunked(void) {
    /* Real PTY byte stream, non-default 8E2 config, 115200 baud. */
    serial_env_t env;
    env_start(&env, 115200u, BH_MODBUS_PARITY_EVEN, 2u,
              BH_MODBUS_SERIAL_FAULT_NONE, 0u, 0u, 0u, 0u,
              300000000ULL, 300000000ULL, 1u);
    bh_energy_sample_t sample = {0};
    assert(bh_energy_monitor_poll(&env.mon, &sample) == BH_MODBUS_OK);
    assert(sample.valid && !sample.stale && sample.sequence == 1u);
    assert(sample.voltage_dv == 2310u && sample.current_ma == 5000u);
    assert(sample.active_power_w == 1131u && sample.apparent_power_va == 1155u);
    assert(sample.power_factor_centi == 98u && sample.frequency_chz == 4998u);
    assert(sample.temperature_dc == 285);
    assert(sample.status == BH_MODBUS_METER_STATUS_MAINS_OK);
    /* RTU request: unit+fc+addr(2)+qty(2)+crc(2) = 8 bytes.
     * Response: unit+fc+bytecount+20 data+crc(2) = 25 bytes. */
    assert(env.serial.bytes_sent == 8u);
    assert(env.serial.bytes_received == 25u);
    assert(bh_modbus_serial_posix_is_open(&env.serial));
    assert(bh_energy_monitor_poll(&env.mon, &sample) == BH_MODBUS_OK);
    assert(sample.valid && sample.sequence == 2u);
    const bh_modbus_serial_server_stats_t *stats =
        bh_modbus_serial_meter_server_stats(&env.server);
    assert(stats->requests >= 2u && stats->responses_sent >= 2u);
    env_stop(&env);

    /* Framed response split into several serial writes with gaps < t1.5
     * (9600 8N1: t1.5 = 1.5625 ms, chunk gap 400 us). */
    serial_env_t env2;
    env_start(&env2, 9600u, BH_MODBUS_PARITY_NONE, 1u,
              BH_MODBUS_SERIAL_FAULT_CHUNKED, 1u, 400000ULL, 0u, 3u,
              300000000ULL, 300000000ULL, 1u);
    assert(bh_energy_monitor_poll(&env2.mon, &sample) == BH_MODBUS_OK);
    assert(sample.valid && sample.sequence == 1u);
    const bh_modbus_serial_server_stats_t *stats2 =
        bh_modbus_serial_meter_server_stats(&env2.server);
    assert(stats2->fault_events == 1u);
    assert(bh_energy_monitor_poll(&env2.mon, &sample) == BH_MODBUS_OK);
    assert(sample.valid && sample.sequence == 2u);
    env_stop(&env2);

    /* Standard 9600 8N1 configuration also works over the PTY. */
    serial_env_t env3;
    env_start(&env3, 9600u, BH_MODBUS_PARITY_NONE, 1u,
              BH_MODBUS_SERIAL_FAULT_NONE, 0u, 0u, 0u, 0u,
              500000000ULL, 300000000ULL, 1u);
    assert(bh_energy_monitor_poll(&env3.mon, &sample) == BH_MODBUS_OK);
    assert(sample.valid && sample.voltage_dv == 2310u);
    env_stop(&env3);
}

static void test_pty_serial_faults_and_recovery(void) {
    struct fault_case {
        bh_modbus_serial_fault_t fault;
        bh_modbus_status_t expected;
        uint64_t timeout_ns;
        uint64_t delay_ns;
        size_t truncate_bytes;
    };
    const struct fault_case cases[] = {
        {BH_MODBUS_SERIAL_FAULT_BAD_CRC, BH_MODBUS_ERR_BAD_CRC, 300000000ULL, 0u, 0u},
        /* Truncated response (>= 4 bytes) is rejected by CRC at t3.5. */
        {BH_MODBUS_SERIAL_FAULT_TRUNCATE, BH_MODBUS_ERR_BAD_CRC, 300000000ULL, 0u, 0u},
        {BH_MODBUS_SERIAL_FAULT_BAD_UNIT, BH_MODBUS_ERR_BAD_UNIT_ID, 300000000ULL, 0u, 0u},
        {BH_MODBUS_SERIAL_FAULT_DROP, BH_MODBUS_ERR_TIMEOUT, 30000000ULL, 0u, 0u},
        {BH_MODBUS_SERIAL_FAULT_DELAY, BH_MODBUS_ERR_TIMEOUT, 30000000ULL, 100000000ULL, 0u},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        serial_env_t env;
        env_start(&env, 115200u, BH_MODBUS_PARITY_NONE, 1u,
                  cases[i].fault, 1u, cases[i].delay_ns, cases[i].truncate_bytes, 0u,
                  cases[i].timeout_ns, 300000000ULL, 1u);
        bh_energy_sample_t sample = {0};
        const bh_modbus_status_t first = bh_energy_monitor_poll(&env.mon, &sample);
        assert(first == cases[i].expected);
        assert(!sample.valid);
        assert(env.mon.failed_polls == 1u);
        assert(env.mon.connection_errors == 1u);
        if (cases[i].fault == BH_MODBUS_SERIAL_FAULT_DELAY) {
            /* Let the delayed reply drain before the next request. */
            sleep_ms(130u);
        }
        /* RTU serial line stays open across frame/protocol errors and
         * recovers without a reconnect. */
        const bh_modbus_status_t second = bh_energy_monitor_poll(&env.mon, &sample);
        assert(second == BH_MODBUS_OK);
        assert(sample.valid && sample.sequence == 1u);
        assert(env.mon.successful_polls == 1u);
        assert(env.serial.opens == 1u);
        assert(bh_modbus_serial_posix_is_open(&env.serial));
        const bh_modbus_serial_server_stats_t *stats =
            bh_modbus_serial_meter_server_stats(&env.server);
        assert(stats->fault_events == 1u);
        env_stop(&env);
    }
}

static void test_serial_wrong_unit_timeout_and_stale(void) {
    /* Client polls unit 2, server unit is 1: ignored -> timeout, then unit 1
     * succeeds on the same open line. */
    serial_env_t env;
    env_start(&env, 115200u, BH_MODBUS_PARITY_NONE, 1u,
              BH_MODBUS_SERIAL_FAULT_NONE, 0u, 0u, 0u, 0u,
              30000000ULL, 30000000ULL, 2u);
    bh_energy_sample_t sample = {0};
    assert(bh_energy_monitor_poll(&env.mon, &sample) == BH_MODBUS_ERR_TIMEOUT);
    assert(env.serial.receive_timeouts >= 1u);
    assert(bh_modbus_serial_posix_is_open(&env.serial));
    env.mon.config.unit_id = 1u;
    assert(bh_energy_monitor_poll(&env.mon, &sample) == BH_MODBUS_OK);
    assert(sample.valid && sample.sequence == 1u);

    /* Stale measurement detection after the stale window elapses. */
    assert(!bh_energy_monitor_is_stale(&env.mon, bh_modbus_serial_posix_now_ns()));
    sleep_ms(40u);
    assert(bh_energy_monitor_is_stale(&env.mon, bh_modbus_serial_posix_now_ns()));
    bh_energy_sample_t last = {0};
    assert(bh_energy_monitor_last_sample(&env.mon, bh_modbus_serial_posix_now_ns(), &last));
    assert(last.stale && !last.valid);
    assert((last.quality & BH_ENERGY_QUALITY_STALE) != 0u);
    env_stop(&env);

    /* Unsupported baud rate fails at open with BAUD_UNSUPPORTED. */
    serial_env_t env2;
    env_start(&env2, 12345u, BH_MODBUS_PARITY_NONE, 1u,
              BH_MODBUS_SERIAL_FAULT_NONE, 0u, 0u, 0u, 0u,
              30000000ULL, 30000000ULL, 1u);
    assert(bh_energy_monitor_poll(&env2.mon, &sample) != BH_MODBUS_OK);
    assert(bh_modbus_serial_posix_last_error(&env2.serial) ==
           BH_MODBUS_SERIAL_ERR_BAUD_UNSUPPORTED);
    env_stop(&env2);
}

static void test_serial_invalidate_and_reopen(void) {
    serial_env_t env;
    env_start(&env, 115200u, BH_MODBUS_PARITY_NONE, 1u,
              BH_MODBUS_SERIAL_FAULT_NONE, 0u, 0u, 0u, 0u,
              300000000ULL, 300000000ULL, 1u);
    bh_energy_sample_t sample = {0};
    assert(bh_energy_monitor_poll(&env.mon, &sample) == BH_MODBUS_OK);
    assert(env.serial.opens == 1u);
    /* Explicit session invalidation closes the port; next poll reopens it. */
    assert(bh_modbus_client_reset_session(&env.mon.client) == BH_MODBUS_OK);
    assert(!bh_modbus_serial_posix_is_open(&env.serial));
    assert(bh_energy_monitor_poll(&env.mon, &sample) == BH_MODBUS_OK);
    assert(sample.valid);
    assert(env.serial.opens == 2u);
    assert(env.serial.reopen_attempts >= 1u);
    env_stop(&env);
    assert(!bh_modbus_serial_posix_is_open(&env.serial));
}

int main(void) {
    test_serial_config_validation();
    test_pty_serial_meter_valid_and_chunked();
    test_pty_serial_faults_and_recovery();
    test_serial_wrong_unit_timeout_and_stale();
    test_serial_invalidate_and_reopen();
    printf("PASS: test_modbus_serial (PTY byte stream, 8E2/8N1/9600, chunked, CRC/truncate/unit/drop/delay recovery, stale, reopen)\n");
    return 0;
}
