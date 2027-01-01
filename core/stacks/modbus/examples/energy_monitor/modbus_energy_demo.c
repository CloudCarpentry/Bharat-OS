#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <errno.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bharat/stacks/modbus/energy_monitor.h"
#include "modbus_meter_server_posix.h"
#include "modbus_tcp_posix.h"

#define DEMO_CHECK(cond)                                                        \
    do {                                                                        \
        if (!(cond)) {                                                          \
            fprintf(stderr, "DEMO FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);\
            exit(1);                                                            \
        }                                                                       \
    } while (0)

typedef struct {
    bh_modbus_meter_sim_t sim;
    bh_modbus_meter_server_t server;
    atomic_bool stop;
    pthread_t thread;
    bool thread_started;
    bh_modbus_posix_t posix;
    bh_modbus_transport_t tr;
    bh_energy_monitor_t mon;
    uint16_t port;
} demo_env_t;

static void demo_sleep_ms(uint64_t ms) {
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000u);
    ts.tv_nsec = (long)((ms % 1000u) * 1000000u);
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
        /* finish the bounded sleep */
    }
}

static void *server_thread_main(void *arg) {
    demo_env_t *env = (demo_env_t *)arg;
    bh_modbus_meter_server_run(&env->server, &env->stop);
    return NULL;
}

static void env_start(demo_env_t *env,
                      bh_modbus_meter_fault_t fault,
                      uint64_t fault_delay_ns,
                      bool close_after_each_response,
                      uint64_t timeout_ns,
                      uint32_t reconnect_attempts,
                      size_t response_chunk_size) {
    memset(env, 0, sizeof(*env));
    bh_modbus_meter_sim_init(&env->sim, 2310u, 5000u, 4998u, 285);

    bh_modbus_meter_server_config_t scfg;
    memset(&scfg, 0, sizeof(scfg));
    scfg.port = 0u;
    scfg.fault = fault;
    scfg.fault_delay_ns = fault_delay_ns;
    scfg.close_after_each_response = close_after_each_response;
    scfg.response_chunk_size = response_chunk_size;
    scfg.response_chunk_delay_ns = (response_chunk_size > 0u) ? 1000ULL : 0ULL;

    DEMO_CHECK(bh_modbus_meter_server_init(&env->server, &scfg, &env->sim, &env->port) == BH_MODBUS_OK);
    DEMO_CHECK(env->port != 0u);
    atomic_init(&env->stop, false);
    DEMO_CHECK(pthread_create(&env->thread, NULL, server_thread_main, env) == 0);
    env->thread_started = true;

    bh_modbus_posix_config_t pcfg;
    memset(&pcfg, 0, sizeof(pcfg));
    pcfg.host = "127.0.0.1";
    pcfg.port = env->port;
    pcfg.connect_timeout_ns = timeout_ns;
    pcfg.default_io_timeout_ns = timeout_ns;
    pcfg.max_connect_attempts = 1u;
    pcfg.max_reconnect_attempts = reconnect_attempts;
    pcfg.retry_delay_ns = 10000000ULL;
    pcfg.allow_non_loopback = false;
    DEMO_CHECK(bh_modbus_posix_init(&env->posix, &pcfg) == BH_MODBUS_OK);
    bh_modbus_posix_fill_transport(&env->posix, &env->tr);

    bh_energy_monitor_config_t mcfg;
    mcfg.unit_id = 1u;
    mcfg.poll_interval_ns = 100000000ULL;
    mcfg.stale_timeout_ns = 300000000ULL;
    mcfg.timeout_ns = timeout_ns;
    DEMO_CHECK(bh_energy_monitor_init(&env->mon, &mcfg, &env->tr) == BH_MODBUS_OK);
}

static void env_stop(demo_env_t *env) {
    atomic_store(&env->stop, true);
    if (env->thread_started) {
        DEMO_CHECK(pthread_join(env->thread, NULL) == 0);
        env->thread_started = false;
    }
    bh_modbus_posix_close(&env->posix);
    bh_modbus_meter_server_close(&env->server);
}

static void scenario_normal(void) {
    demo_env_t env;
    env_start(&env, BH_MODBUS_METER_FAULT_NONE, 0u, false, 300000000ULL, 2u, 0u);
    bh_energy_sample_t sample = {0};
    DEMO_CHECK(bh_energy_monitor_poll(&env.mon, &sample) == BH_MODBUS_OK);
    DEMO_CHECK(sample.valid && sample.sequence == 1u);
    DEMO_CHECK(sample.voltage_dv == 2310u && sample.current_ma == 5000u);
    DEMO_CHECK(sample.active_power_w == 1131u && sample.apparent_power_va == 1155u);
    DEMO_CHECK(sample.frequency_chz == 4998u && sample.temperature_dc == 285);
    DEMO_CHECK(env.mon.successful_polls == 1u && env.mon.failed_polls == 0u);
    const bh_modbus_meter_server_stats_t *stats = bh_modbus_meter_server_stats(&env.server);
    DEMO_CHECK(stats->requests >= 1u && stats->responses_sent >= 1u);
    printf("{\"scenario\":\"normal_loopback_tcp\",\"result\":\"PASS\","
           "\"voltage_v\":%u.%01u,\"current_a\":%u.%03u,\"active_power_w\":%u,"
           "\"apparent_power_va\":%u,\"power_factor\":%u.%02u,"
           "\"frequency_hz\":%u.%02u,\"temperature_c\":%s%u.%01u,"
           "\"status\":%u,\"successful_polls\":%" PRIu64 ",\"failed_polls\":%" PRIu64 "}\n",
           sample.voltage_dv / 10u, sample.voltage_dv % 10u,
           sample.current_ma / 1000u, sample.current_ma % 1000u,
           sample.active_power_w, sample.apparent_power_va,
           sample.power_factor_centi / 100u, sample.power_factor_centi % 100u,
           sample.frequency_chz / 100u, sample.frequency_chz % 100u,
           (sample.temperature_dc < 0) ? "-" : "",
           (unsigned)((sample.temperature_dc < 0) ? -sample.temperature_dc : sample.temperature_dc) / 10u,
           (unsigned)((sample.temperature_dc < 0) ? -sample.temperature_dc : sample.temperature_dc) % 10u,
           sample.status, env.mon.successful_polls, env.mon.failed_polls);
    env_stop(&env);
}

static void scenario_disconnect_and_reconnect(void) {
    demo_env_t env;
    env_start(&env, BH_MODBUS_METER_FAULT_DISCONNECT, 0u, false, 300000000ULL, 2u, 0u);
    bh_energy_sample_t sample = {0};
    const bh_modbus_status_t st1 = bh_energy_monitor_poll(&env.mon, &sample);
    DEMO_CHECK(st1 == BH_MODBUS_ERR_TRANSPORT);
    DEMO_CHECK(!sample.valid && env.mon.failed_polls == 1u && env.mon.connection_errors == 1u);
    const bh_modbus_status_t st2 = bh_energy_monitor_poll(&env.mon, &sample);
    DEMO_CHECK(st2 == BH_MODBUS_OK && sample.valid);
    DEMO_CHECK(env.mon.successful_polls == 1u && env.posix.reconnect_attempts >= 1u);
    const bh_modbus_meter_server_stats_t *stats = bh_modbus_meter_server_stats(&env.server);
    DEMO_CHECK(stats->accepted_connections >= 2u);
    printf("{\"scenario\":\"server_disconnect_and_reconnect\",\"result\":\"PASS\","
           "\"first_status\":\"%s\",\"second_status\":\"%s\",\"connections\":%" PRIu64
           ",\"reconnect_attempts\":%" PRIu64 ",\"session_faults\":%u}\n",
           "TRANSPORT", "OK", stats->accepted_connections,
           env.posix.reconnect_attempts, env.mon.client.session_faults);
    env_stop(&env);
}

static void scenario_truncated(void) {
    demo_env_t env;
    env_start(&env, BH_MODBUS_METER_FAULT_TRUNCATE, 0u, false, 300000000ULL, 2u, 0u);
    bh_energy_sample_t sample = {0};
    const bh_modbus_status_t st1 = bh_energy_monitor_poll(&env.mon, &sample);
    DEMO_CHECK(st1 == BH_MODBUS_ERR_TRANSPORT);
    DEMO_CHECK(env.posix.eof);
    DEMO_CHECK(env.mon.failed_polls == 1u);
    DEMO_CHECK(bh_energy_monitor_poll(&env.mon, &sample) == BH_MODBUS_OK && sample.valid);
    DEMO_CHECK(env.posix.reconnect_attempts >= 1u);
    printf("{\"scenario\":\"truncated_response_eof_recovery\",\"result\":\"PASS\","
           "\"first_status\":\"TRANSPORT\",\"eof_reported\":true,\"recovered\":true,"
           "\"reconnect_attempts\":%" PRIu64 "}\n",
           env.posix.reconnect_attempts);
    env_stop(&env);
}

static void scenario_partial_timeout(void) {
    demo_env_t env;
    env_start(&env, BH_MODBUS_METER_FAULT_PARTIAL_TIMEOUT, 100000000ULL, false,
              20000000ULL, 2u, 0u);
    bh_energy_sample_t sample = {0};
    const bh_modbus_status_t st1 = bh_energy_monitor_poll(&env.mon, &sample);
    DEMO_CHECK(st1 == BH_MODBUS_ERR_TIMEOUT);
    DEMO_CHECK(!bh_modbus_posix_is_connected(&env.posix));
    DEMO_CHECK(bh_modbus_posix_last_error(&env.posix) == BH_MODBUS_POSIX_ERR_TIMEOUT);
    DEMO_CHECK(env.mon.failed_polls == 1u && env.mon.connection_errors == 1u);
    /* Let the fault-injection delay finish, then verify a clean reconnect. */
    demo_sleep_ms(150u);
    DEMO_CHECK(bh_energy_monitor_poll(&env.mon, &sample) == BH_MODBUS_OK && sample.valid);
    DEMO_CHECK(env.posix.reconnect_attempts >= 1u);
    printf("{\"scenario\":\"partial_response_timeout_recovery\",\"result\":\"PASS\","
           "\"first_status\":\"TIMEOUT\",\"socket_closed_on_timeout\":true,"
           "\"recovered\":true,\"reconnect_attempts\":%" PRIu64 "}\n",
           env.posix.reconnect_attempts);
    env_stop(&env);
}

static void scenario_bad_tx_and_extra(void) {
    demo_env_t env;
    env_start(&env, BH_MODBUS_METER_FAULT_BAD_TX_ID, 0u, false, 300000000ULL, 2u, 0u);
    bh_energy_sample_t sample = {0};
    DEMO_CHECK(bh_energy_monitor_poll(&env.mon, &sample) == BH_MODBUS_ERR_BAD_TX_ID);
    DEMO_CHECK(env.mon.failed_polls == 1u);
    DEMO_CHECK(bh_energy_monitor_poll(&env.mon, &sample) == BH_MODBUS_OK && sample.valid);
    const uint64_t tx_conn = env.posix.reconnect_attempts;
    env_stop(&env);

    demo_env_t env2;
    env_start(&env2, BH_MODBUS_METER_FAULT_EXTRA_RESPONSE, 0u, false, 300000000ULL, 2u, 0u);
    DEMO_CHECK(bh_energy_monitor_poll(&env2.mon, &sample) == BH_MODBUS_ERR_BAD_FRAME);
    DEMO_CHECK(env2.mon.failed_polls == 1u);
    DEMO_CHECK(bh_energy_monitor_poll(&env2.mon, &sample) == BH_MODBUS_OK && sample.valid);
    printf("{\"scenario\":\"invalid_tx_id_and_unexpected_extra_response\",\"result\":\"PASS\","
           "\"bad_tx_recovered\":true,\"extra_response_rejected\":true,"
           "\"bad_tx_reconnects\":%" PRIu64 ",\"extra_reconnects\":%" PRIu64 "}\n",
           tx_conn, env2.posix.reconnect_attempts);
    env_stop(&env2);
}

static void scenario_close_after_each(void) {
    demo_env_t env;
    env_start(&env, BH_MODBUS_METER_FAULT_NONE, 0u, true, 300000000ULL, 2u, 0u);
    bh_energy_sample_t sample = {0};
    uint64_t valid = 0u;
    uint64_t failed = 0u;
    for (int i = 0; i < 4 && valid < 2u; i++) {
        const bh_modbus_status_t st = bh_energy_monitor_poll(&env.mon, &sample);
        if (st == BH_MODBUS_OK && sample.valid) {
            valid++;
        } else {
            failed++;
        }
    }
    DEMO_CHECK(valid == 2u);
    DEMO_CHECK(env.posix.reconnect_attempts >= 1u);
    const bh_modbus_meter_server_stats_t *stats = bh_modbus_meter_server_stats(&env.server);
    DEMO_CHECK(stats->accepted_connections >= 2u);
    printf("{\"scenario\":\"reconnect_after_server_close\",\"result\":\"PASS\","
           "\"valid_samples\":%" PRIu64 ",\"failed_polls\":%" PRIu64
           ",\"connections\":%" PRIu64 ",\"reconnect_attempts\":%" PRIu64 "}\n",
           valid, failed, stats->accepted_connections, env.posix.reconnect_attempts);
    env_stop(&env);
}

static void scenario_write_rejected(void) {
    demo_env_t env;
    env_start(&env, BH_MODBUS_METER_FAULT_NONE, 0u, false, 300000000ULL, 2u, 0u);
    bh_modbus_pdu_t req = {0};
    req.fc = BH_MODBUS_FC_WRITE_SINGLE_REG;
    bh_modbus_put_be16(req.data + 0u, 0u);
    bh_modbus_put_be16(req.data + 2u, 9999u);
    req.data_len = 4u;
    uint8_t frame[BH_MODBUS_TCP_MAX_ADU];
    size_t frame_len = 0u;
    DEMO_CHECK(bh_modbus_tcp_encode(0x7777u, 1u, &req, frame, sizeof(frame), &frame_len) == BH_MODBUS_OK);
    const uint64_t deadline = bh_modbus_posix_now_ns() + 300000000ULL;
    DEMO_CHECK(env.tr.send_deadline(env.tr.ctx, frame, frame_len, deadline) == 0);

    bh_modbus_tcp_stream_t stream;
    DEMO_CHECK(bh_modbus_tcp_stream_init(&stream) == BH_MODBUS_OK);
    bh_modbus_tcp_header_t hdr = {0};
    bh_modbus_pdu_t resp = {0};
    uint8_t rx[BH_MODBUS_TCP_MAX_ADU];
    bool got = false;
    for (int i = 0; i < 8 && !got; i++) {
        size_t rx_len = 0u;
        DEMO_CHECK(env.tr.recv(env.tr.ctx, rx, sizeof(rx), &rx_len, deadline) == 0);
        DEMO_CHECK(bh_modbus_tcp_stream_feed(&stream, rx, rx_len) == BH_MODBUS_OK);
        const bh_modbus_status_t st = bh_modbus_tcp_stream_next(&stream, &hdr, &resp);
        if (st == BH_MODBUS_OK) {
            got = true;
        } else {
            DEMO_CHECK(st == BH_MODBUS_NEED_MORE);
        }
    }
    DEMO_CHECK(got);
    DEMO_CHECK(hdr.transaction_id == 0x7777u);
    DEMO_CHECK(resp.fc == (BH_MODBUS_FC_WRITE_SINGLE_REG | BH_MODBUS_FC_EXCEPTION_BIT));
    DEMO_CHECK(resp.data_len == 1u && resp.data[0] == BH_MODBUS_EX_ILLEGAL_FUNCTION);
    DEMO_CHECK(env.sim.holding_regs[0] == 2300u);
    const bh_modbus_meter_server_stats_t *stats = bh_modbus_meter_server_stats(&env.server);
    DEMO_CHECK(stats->exceptions_sent >= 1u);
    printf("{\"scenario\":\"register_write_rejected\",\"result\":\"PASS\","
           "\"function\":6,\"exception_function\":%u,\"exception_code\":%u,"
           "\"holding_reg0_unchanged\":%u,\"exceptions_sent\":%" PRIu64 "}\n",
           (unsigned)resp.fc, (unsigned)resp.data[0],
           (unsigned)env.sim.holding_regs[0], stats->exceptions_sent);
    env_stop(&env);
}

static int serve_mode(int argc, char **argv) {
    uint16_t port = 1502u;
    uint64_t max_requests = 0u;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            const unsigned long v = strtoul(argv[++i], NULL, 10);
            if (v > 65535ul) {
                fprintf(stderr, "error: invalid --port\n");
                return 2;
            }
            port = (uint16_t)v;
        } else if (strcmp(argv[i], "--max-requests") == 0 && i + 1 < argc) {
            max_requests = strtoull(argv[++i], NULL, 10);
        } else {
            fprintf(stderr, "error: unknown serve option %s\n", argv[i]);
            return 2;
        }
    }

    bh_modbus_meter_sim_t sim;
    bh_modbus_meter_sim_init(&sim, 2310u, 5000u, 4998u, 285);
    bh_modbus_meter_server_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.port = port;
    cfg.fault = BH_MODBUS_METER_FAULT_NONE;
    cfg.max_requests = max_requests;
    bh_modbus_meter_server_t server;
    uint16_t actual_port = 0u;
    if (bh_modbus_meter_server_init(&server, &cfg, &sim, &actual_port) != BH_MODBUS_OK) {
        fprintf(stderr, "error: server init failed\n");
        return 1;
    }
    printf("PORT %u\n", (unsigned)actual_port);
    fflush(stdout);
    atomic_bool stop;
    atomic_init(&stop, false);
    bh_modbus_meter_server_run(&server, &stop);
    bh_modbus_meter_server_close(&server);
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "serve") == 0) {
        return serve_mode(argc, argv);
    }
    if (argc > 1 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
        printf("Usage: modbus_energy_demo [all]\n"
               "       modbus_energy_demo serve [--port N] [--max-requests N]\n");
        return 0;
    }
    printf("BH-PROTO-001C Modbus TCP energy demo (loopback only, simulated read-only meter)\n");
    scenario_normal();
    scenario_disconnect_and_reconnect();
    scenario_truncated();
    scenario_partial_timeout();
    scenario_bad_tx_and_extra();
    scenario_close_after_each();
    scenario_write_rejected();
    printf("PASS: modbus_energy_demo (all scenarios)\n");
    return 0;
}
