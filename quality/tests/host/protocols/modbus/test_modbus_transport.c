#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "bharat/stacks/modbus/energy_monitor.h"
#include "modbus_meter_server_posix.h"
#include "modbus_tcp_posix.h"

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
} test_env_t;

static void sleep_ms(uint64_t ms) {
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000u);
    ts.tv_nsec = (long)((ms % 1000u) * 1000000u);
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

static void *server_thread_main(void *arg) {
    test_env_t *env = (test_env_t *)arg;
    bh_modbus_meter_server_run(&env->server, &env->stop);
    return NULL;
}

static void env_start(test_env_t *env,
                      bh_modbus_meter_fault_t fault,
                      uint64_t fault_delay_ns,
                      bool close_after_each,
                      uint64_t timeout_ns,
                      uint32_t reconnect_attempts,
                      size_t chunk_size,
                      int send_buffer_bytes) {
    memset(env, 0, sizeof(*env));
    bh_modbus_meter_sim_init(&env->sim, 2310u, 5000u, 4998u, 285);

    bh_modbus_meter_server_config_t scfg;
    memset(&scfg, 0, sizeof(scfg));
    scfg.port = 0u;
    scfg.fault = fault;
    scfg.fault_delay_ns = fault_delay_ns;
    scfg.close_after_each_response = close_after_each;
    scfg.response_chunk_size = chunk_size;
    scfg.response_chunk_delay_ns = (chunk_size > 0u) ? 1000000ULL : 0ULL;

    assert(bh_modbus_meter_server_init(&env->server, &scfg, &env->sim, &env->port) == BH_MODBUS_OK);
    assert(env->port != 0u);
    atomic_init(&env->stop, false);
    assert(pthread_create(&env->thread, NULL, server_thread_main, env) == 0);
    env->thread_started = true;

    bh_modbus_posix_config_t pcfg;
    memset(&pcfg, 0, sizeof(pcfg));
    pcfg.host = "127.0.0.1";
    pcfg.port = env->port;
    pcfg.connect_timeout_ns = timeout_ns < 100000000ULL ? timeout_ns : 100000000ULL;
    pcfg.default_io_timeout_ns = timeout_ns;
    pcfg.max_connect_attempts = 1u;
    pcfg.max_reconnect_attempts = reconnect_attempts;
    pcfg.retry_delay_ns = 2000000ULL;
    pcfg.allow_non_loopback = false;
    pcfg.send_buffer_bytes = send_buffer_bytes;
    assert(bh_modbus_posix_init(&env->posix, &pcfg) == BH_MODBUS_OK);
    bh_modbus_posix_fill_transport(&env->posix, &env->tr);

    bh_energy_monitor_config_t mcfg;
    mcfg.unit_id = 1u;
    mcfg.poll_interval_ns = 100000000ULL;
    mcfg.stale_timeout_ns = 300000000ULL;
    mcfg.timeout_ns = timeout_ns;
    assert(bh_energy_monitor_init(&env->mon, &mcfg, &env->tr) == BH_MODBUS_OK);
}

static void env_stop(test_env_t *env) {
    atomic_store(&env->stop, true);
    if (env->thread_started) {
        assert(pthread_join(env->thread, NULL) == 0);
        env->thread_started = false;
    }
    bh_modbus_posix_close(&env->posix);
    bh_modbus_meter_server_close(&env->server);
}

static void test_loopback_only_refused_and_bounded_reconnect(void) {
    /* Non-loopback destination is rejected before any socket connect. */
    bh_modbus_posix_t bad;
    bh_modbus_posix_config_t bad_cfg;
    memset(&bad_cfg, 0, sizeof(bad_cfg));
    bad_cfg.host = "192.0.2.1";
    bad_cfg.port = 502u;
    assert(bh_modbus_posix_init(&bad, &bad_cfg) == BH_MODBUS_ERR_INVALID_ARG);
    assert(bh_modbus_posix_last_error(&bad) == BH_MODBUS_POSIX_ERR_LOOPBACK_REQUIRED);

    /* Reserve an ephemeral loopback port, then close it to force refusal. */
    bh_modbus_posix_listener_t listener;
    uint16_t closed_port = 0u;
    assert(bh_modbus_posix_listener_init(&listener, 0u, &closed_port) == BH_MODBUS_OK);
    assert(closed_port != 0u);
    bh_modbus_posix_listener_close(&listener);

    bh_modbus_posix_t refused;
    bh_modbus_posix_config_t rcfg;
    memset(&rcfg, 0, sizeof(rcfg));
    rcfg.host = "127.0.0.1";
    rcfg.port = closed_port;
    rcfg.connect_timeout_ns = 50000000ULL;
    rcfg.default_io_timeout_ns = 50000000ULL;
    rcfg.max_connect_attempts = 2u;
    rcfg.max_reconnect_attempts = 2u;
    rcfg.retry_delay_ns = 1000000ULL;
    assert(bh_modbus_posix_init(&refused, &rcfg) == BH_MODBUS_OK);
    bh_modbus_transport_t rtr;
    bh_modbus_posix_fill_transport(&refused, &rtr);
    const uint8_t tiny[4] = {0};
    const uint64_t deadline = bh_modbus_posix_now_ns() + 100000000ULL;
    assert(rtr.send_deadline(rtr.ctx, tiny, sizeof(tiny), deadline) != 0);
    assert(bh_modbus_posix_last_error(&refused) == BH_MODBUS_POSIX_ERR_CONNECT_REFUSED);
    assert(refused.connect_attempts == 2u);
    bh_modbus_posix_close(&refused);

    /* Expired deadline fails immediately without connecting. */
    bh_modbus_posix_t expired;
    assert(bh_modbus_posix_init(&expired, &rcfg) == BH_MODBUS_OK);
    bh_modbus_posix_fill_transport(&expired, &rtr);
    assert(rtr.send_deadline(rtr.ctx, tiny, sizeof(tiny), 1u) != 0);
    assert(bh_modbus_posix_last_error(&expired) == BH_MODBUS_POSIX_ERR_TIMEOUT);
    bh_modbus_posix_close(&expired);

    /* Reconnect attempts are bounded after the server disappears. */
    test_env_t env;
    env_start(&env, BH_MODBUS_METER_FAULT_NONE, 0u, false, 200000000ULL, 2u, 0u, 0);
    bh_energy_sample_t sample = {0};
    assert(bh_energy_monitor_poll(&env.mon, &sample) == BH_MODBUS_OK);
    assert(sample.valid);
    atomic_store(&env.stop, true);
    assert(pthread_join(env.thread, NULL) == 0);
    env.thread_started = false;
    bh_modbus_meter_server_close(&env.server); /* port is now closed */
    bh_modbus_posix_invalidate(&env.posix);
    const uint8_t req[4] = {0};
    const uint64_t dl2 = bh_modbus_posix_now_ns() + 100000000ULL;
    assert(env.tr.send_deadline(env.tr.ctx, req, sizeof(req), dl2) != 0);
    assert(bh_modbus_posix_last_error(&env.posix) == BH_MODBUS_POSIX_ERR_RECONNECT_EXHAUSTED);
    assert(env.posix.reconnect_attempts == 2u);
    bh_modbus_posix_close(&env.posix);
}

static void test_real_fragmented_meter_session(void) {
    test_env_t env;
    env_start(&env, BH_MODBUS_METER_FAULT_NONE, 0u, false, 500000000ULL, 2u, 3u, 0);
    bh_energy_sample_t sample = {0};
    assert(bh_energy_monitor_poll(&env.mon, &sample) == BH_MODBUS_OK);
    assert(sample.valid && sample.sequence == 1u);
    assert(sample.voltage_dv == 2310u && sample.current_ma == 5000u);
    assert(sample.active_power_w == 1131u && sample.apparent_power_va == 1155u);
    assert(sample.frequency_chz == 4998u && sample.temperature_dc == 285);
    assert(sample.status == BH_MODBUS_METER_STATUS_MAINS_OK);
    assert(env.posix.bytes_sent == 12u);
    assert(env.posix.bytes_received >= 29u);
    assert(bh_modbus_posix_is_connected(&env.posix));
    assert(bh_energy_monitor_poll(&env.mon, &sample) == BH_MODBUS_OK);
    assert(sample.valid && sample.sequence == 2u);
    assert(env.mon.successful_polls == 2u && env.mon.failed_polls == 0u);
    const bh_modbus_meter_server_stats_t *stats = bh_modbus_meter_server_stats(&env.server);
    assert(stats->requests >= 2u && stats->responses_sent >= 2u);
    env_stop(&env);
}

typedef struct {
    int listen_fd;
    uint16_t port;
    pthread_t thread;
} raw_server_t;

static void *raw_no_read_server(void *arg) {
    raw_server_t *raw = (raw_server_t *)arg;
    int fd = accept(raw->listen_fd, NULL, NULL);
    if (fd >= 0) {
        sleep_ms(350u);
        (void)close(fd);
    }
    return NULL;
}

static uint8_t g_big_send[1024u * 1024u];

static void test_partial_send_bounded_by_deadline(void) {
    raw_server_t raw;
    raw.listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    assert(raw.listen_fd >= 0);
    int one = 1;
    assert(setsockopt(raw.listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)) == 0);
    int small = 4096;
    (void)setsockopt(raw.listen_fd, SOL_SOCKET, SO_RCVBUF, &small, sizeof(small));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    assert(bind(raw.listen_fd, (const struct sockaddr *)&addr, sizeof(addr)) == 0);
    socklen_t alen = sizeof(addr);
    assert(getsockname(raw.listen_fd, (struct sockaddr *)&addr, &alen) == 0);
    raw.port = ntohs(addr.sin_port);
    assert(raw.port != 0u);
    assert(listen(raw.listen_fd, 1) == 0);
    assert(pthread_create(&raw.thread, NULL, raw_no_read_server, &raw) == 0);

    memset(g_big_send, 0x5A, sizeof(g_big_send));
    bh_modbus_posix_t ctx;
    bh_modbus_posix_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.host = "127.0.0.1";
    cfg.port = raw.port;
    cfg.connect_timeout_ns = 200000000ULL;
    cfg.default_io_timeout_ns = 200000000ULL;
    cfg.max_connect_attempts = 1u;
    cfg.max_reconnect_attempts = 0u;
    cfg.send_buffer_bytes = 4096;
    assert(bh_modbus_posix_init(&ctx, &cfg) == BH_MODBUS_OK);
    bh_modbus_transport_t tr;
    bh_modbus_posix_fill_transport(&ctx, &tr);

    const uint64_t deadline = bh_modbus_posix_now_ns() + 120000000ULL;
    assert(tr.send_deadline(tr.ctx, g_big_send, sizeof(g_big_send), deadline) != 0);
    assert(bh_modbus_posix_last_error(&ctx) == BH_MODBUS_POSIX_ERR_TIMEOUT);
    assert(ctx.bytes_sent > 0u && ctx.bytes_sent < (uint64_t)sizeof(g_big_send));
    assert(!bh_modbus_posix_is_connected(&ctx));
    bh_modbus_posix_close(&ctx);
    assert(pthread_join(raw.thread, NULL) == 0);
    (void)close(raw.listen_fd);
}

static void test_session_recovery_with_real_tcp(void) {
    struct fault_case {
        bh_modbus_meter_fault_t fault;
        bh_modbus_status_t expected;
        uint64_t timeout_ns;
        uint64_t delay_ns;
        bool need_wait;
    };
    const struct fault_case cases[] = {
        {BH_MODBUS_METER_FAULT_DISCONNECT, BH_MODBUS_ERR_TRANSPORT, 300000000ULL, 0u, false},
        {BH_MODBUS_METER_FAULT_TRUNCATE, BH_MODBUS_ERR_TRANSPORT, 300000000ULL, 0u, false},
        {BH_MODBUS_METER_FAULT_PARTIAL_TIMEOUT, BH_MODBUS_ERR_TIMEOUT, 20000000ULL, 100000000ULL, true},
        {BH_MODBUS_METER_FAULT_BAD_TX_ID, BH_MODBUS_ERR_BAD_TX_ID, 300000000ULL, 0u, false},
        {BH_MODBUS_METER_FAULT_BAD_PROTO_ID, BH_MODBUS_ERR_BAD_PROTO_ID, 300000000ULL, 0u, false},
        {BH_MODBUS_METER_FAULT_EXTRA_RESPONSE, BH_MODBUS_ERR_BAD_FRAME, 300000000ULL, 0u, false},
        {BH_MODBUS_METER_FAULT_DELAY, BH_MODBUS_ERR_TIMEOUT, 20000000ULL, 100000000ULL, true},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        test_env_t env;
        env_start(&env, cases[i].fault, cases[i].delay_ns, false,
                  cases[i].timeout_ns, 2u, 0u, 0);
        bh_energy_sample_t sample = {0};
        const bh_modbus_status_t first = bh_energy_monitor_poll(&env.mon, &sample);
        assert(first == cases[i].expected);
        assert(!sample.valid);
        assert(env.mon.failed_polls == 1u);
        assert(env.mon.connection_errors == 1u);
        assert(env.mon.client.session_faults == 1u);
        assert(!bh_modbus_posix_is_connected(&env.posix));
        if (cases[i].need_wait) {
            sleep_ms(150u);
        }
        assert(bh_energy_monitor_poll(&env.mon, &sample) == BH_MODBUS_OK);
        assert(sample.valid);
        assert(env.mon.successful_polls == 1u);
        assert(env.posix.reconnect_attempts >= 1u);
        const bh_modbus_meter_server_stats_t *stats = bh_modbus_meter_server_stats(&env.server);
        assert(stats->accepted_connections >= 2u);
        assert(stats->fault_events == 1u);
        env_stop(&env);
    }
}

static void test_reconnect_after_server_close(void) {
    test_env_t env;
    env_start(&env, BH_MODBUS_METER_FAULT_NONE, 0u, true, 300000000ULL, 2u, 0u, 0);
    bh_energy_sample_t sample = {0};
    uint64_t valid = 0u;
    for (int i = 0; i < 4 && valid < 2u; i++) {
        if (bh_energy_monitor_poll(&env.mon, &sample) == BH_MODBUS_OK && sample.valid) {
            valid++;
        }
    }
    assert(valid == 2u);
    assert(env.posix.reconnect_attempts >= 1u);
    const bh_modbus_meter_server_stats_t *stats = bh_modbus_meter_server_stats(&env.server);
    assert(stats->accepted_connections >= 2u);
    env_stop(&env);
}

int main(void) {
    test_loopback_only_refused_and_bounded_reconnect();
    test_real_fragmented_meter_session();
    test_partial_send_bounded_by_deadline();
    test_session_recovery_with_real_tcp();
    test_reconnect_after_server_close();
    printf("PASS: test_modbus_transport (real loopback TCP, fragments, partial send, sessions, reconnect)\n");
    return 0;
}
