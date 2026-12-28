#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 600
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

/* BH-PROTO-001D host benchmark harness (not part of the freestanding library).
 * Measures per-transaction latency, idle-wait CPU time, recovery latency and
 * success/timeout counts for Modbus RTU over a host PTY and Modbus TCP over
 * loopback. Prints one JSON object per line.
 *
 * PTY caveat: a pseudo-terminal delivers bytes without emulating baud-rate
 * serialisation. RTU latency here therefore reflects t1.5/t3.5 timer waits and
 * software processing, NOT physical wire transmission time. */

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
#include "modbus_meter_serial_server_posix.h"
#include "modbus_meter_server_posix.h"
#include "modbus_serial_posix.h"
#include "modbus_tcp_posix.h"

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ((uint64_t)ts.tv_sec * 1000000000ULL) + (uint64_t)ts.tv_nsec;
}

static uint64_t cpu_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return ((uint64_t)ts.tv_sec * 1000000000ULL) + (uint64_t)ts.tv_nsec;
}

typedef struct {
    uint64_t min_ns;
    uint64_t max_ns;
    uint64_t total_ns;
    uint64_t p95_ns;
    uint64_t attempts;
    uint64_t successes;
    uint64_t timeouts;
    uint64_t other_errors;
} lat_stats_t;

static int cmp_u64(const void *a, const void *b) {
    const uint64_t x = *(const uint64_t *)a;
    const uint64_t y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

static void record_lat(lat_stats_t *s,
                       uint64_t *samples,
                       size_t cap,
                       bh_modbus_status_t st,
                       uint64_t dt) {
    if (s->successes + s->timeouts + s->other_errors < cap) {
        samples[s->successes + s->timeouts + s->other_errors] = dt;
    }
    s->attempts++;
    if (st == BH_MODBUS_OK) {
        s->successes++;
        if (s->successes == 1u || dt < s->min_ns) {
            s->min_ns = dt;
        }
        if (dt > s->max_ns) {
            s->max_ns = dt;
        }
        s->total_ns += dt;
    } else if (st == BH_MODBUS_ERR_TIMEOUT) {
        s->timeouts++;
    } else {
        s->other_errors++;
    }
}

static void finish_lat(lat_stats_t *s, uint64_t *samples) {
    const uint64_t n = s->attempts;
    if (n > 0u) {
        qsort(samples, (size_t)n, sizeof(uint64_t), cmp_u64);
        uint64_t idx = (n * 95u) / 100u;
        if (idx >= n) {
            idx = n - 1u;
        }
        s->p95_ns = samples[idx];
    }
}

/* ---------------------------- RTU over PTY ------------------------------- */

typedef struct {
    bh_modbus_meter_sim_t sim;
    bh_modbus_serial_meter_server_t server;
    atomic_bool stop;
    pthread_t thread;
    bh_modbus_serial_posix_t serial;
    bh_modbus_transport_t tr;
    bh_energy_monitor_t mon;
    bh_modbus_rtu_config_t rtu;
} rtu_bench_env_t;

static void *rtu_bench_thread(void *arg) {
    rtu_bench_env_t *env = (rtu_bench_env_t *)arg;
    bh_modbus_serial_meter_server_run(&env->server, &env->stop);
    return NULL;
}

static void rtu_bench_start(rtu_bench_env_t *env,
                            uint32_t baud,
                            bh_modbus_serial_fault_t fault,
                            uint32_t fault_at,
                            uint64_t timeout_ns) {
    memset(env, 0, sizeof(*env));
    bh_modbus_meter_sim_init(&env->sim, 2310u, 5000u, 4998u, 285);
    bh_modbus_serial_server_config_t scfg;
    memset(&scfg, 0, sizeof(scfg));
    scfg.rtu.baud_rate = baud;
    scfg.rtu.parity = BH_MODBUS_PARITY_NONE;
    scfg.rtu.stop_bits = 1u;
    scfg.unit_id = 1u;
    scfg.fault = fault;
    scfg.fault_at_request = fault_at;
    if (bh_modbus_serial_meter_server_init(&env->server, &scfg, &env->sim) != BH_MODBUS_OK) {
        fprintf(stderr, "bench: serial server init failed\n");
        exit(2);
    }
    atomic_init(&env->stop, false);
    if (pthread_create(&env->thread, NULL, rtu_bench_thread, env) != 0) {
        fprintf(stderr, "bench: thread create failed\n");
        exit(2);
    }
    env->rtu.baud_rate = baud;
    env->rtu.parity = BH_MODBUS_PARITY_NONE;
    env->rtu.stop_bits = 1u;
    bh_modbus_serial_config_t ccfg;
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.device_path = bh_modbus_serial_meter_server_slave_path(&env->server);
    ccfg.rtu = env->rtu;
    ccfg.default_io_timeout_ns = timeout_ns;
    ccfg.max_open_attempts = 2u;
    ccfg.reopen_delay_ns = 2000000ULL;
    if (bh_modbus_serial_posix_init(&env->serial, &ccfg) != BH_MODBUS_OK) {
        fprintf(stderr, "bench: serial client init failed\n");
        exit(2);
    }
    bh_modbus_serial_posix_fill_transport(&env->serial, &env->tr);
    bh_energy_monitor_config_t mcfg;
    memset(&mcfg, 0, sizeof(mcfg));
    mcfg.unit_id = 1u;
    mcfg.poll_interval_ns = 100000000ULL;
    mcfg.stale_timeout_ns = 300000000ULL;
    mcfg.timeout_ns = timeout_ns;
    if (bh_energy_monitor_init_ex(&env->mon, &mcfg, BH_ENERGY_TRANSPORT_RTU,
                                  &env->rtu, &env->tr) != BH_MODBUS_OK) {
        fprintf(stderr, "bench: monitor init failed\n");
        exit(2);
    }
}

static void rtu_bench_stop(rtu_bench_env_t *env) {
    atomic_store(&env->stop, true);
    pthread_join(env->thread, NULL);
    bh_modbus_serial_posix_close(&env->serial);
    bh_modbus_serial_meter_server_close(&env->server);
}

static void bench_rtu(uint32_t baud, uint64_t iterations) {
    rtu_bench_env_t env;
    rtu_bench_start(&env, baud, BH_MODBUS_SERIAL_FAULT_NONE, 0u, 300000000ULL);
    bh_energy_sample_t sample = {0};
    /* Warm-up. */
    for (int i = 0; i < 2; i++) {
        (void)bh_energy_monitor_poll(&env.mon, &sample);
    }
    uint64_t *samples = calloc((size_t)iterations, sizeof(uint64_t));
    if (!samples) {
        exit(2);
    }
    lat_stats_t ls;
    memset(&ls, 0, sizeof(ls));
    for (uint64_t i = 0; i < iterations; i++) {
        const uint64_t t0 = now_ns();
        const bh_modbus_status_t st = bh_energy_monitor_poll(&env.mon, &sample);
        const uint64_t dt = now_ns() - t0;
        record_lat(&ls, samples, (size_t)iterations, st, dt);
    }
    finish_lat(&ls, samples);
    const uint64_t mean = (ls.attempts > 0u) ? (ls.total_ns / ls.attempts) : 0u;
    /* Theoretical wire time at this baud: 8-byte request + 25-byte response,
     * 10 bits/char (8N1). PTY does not emulate this delay. */
    const uint64_t wire_ns = (uint64_t)((8 + 25) * 10) * 1000000000ULL / (uint64_t)baud;
    const bh_modbus_rtu_stream_t *stream = &env.mon.client.rtu_stream;
    printf("{\"bench\":\"rtu_pty\",\"baud\":%u,\"config\":\"8N1\",\"iterations\":%" PRIu64
           ",\"successes\":%" PRIu64 ",\"timeouts\":%" PRIu64 ",\"other_errors\":%" PRIu64
           ",\"latency_min_us\":%" PRIu64 ",\"latency_mean_us\":%" PRIu64
           ",\"latency_p95_us\":%" PRIu64 ",\"latency_max_us\":%" PRIu64
           ",\"t15_ns\":%" PRIu64 ",\"t35_ns\":%" PRIu64
           ",\"theoretical_wire_us\":%" PRIu64
           ",\"frames_emitted\":%" PRIu64 ",\"tcp_like_chunk_bytes\":0,"
           "\"serial_opens\":%" PRIu64 ",\"bytes_sent\":%" PRIu64
           ",\"bytes_received\":%" PRIu64 "}\n",
           (unsigned)baud, iterations, ls.successes, ls.timeouts, ls.other_errors,
           ls.min_ns / 1000u, mean / 1000u, ls.p95_ns / 1000u, ls.max_ns / 1000u,
           (uint64_t)stream->timing.t15_ns, (uint64_t)stream->timing.t35_ns,
           wire_ns / 1000u, (uint64_t)stream->frames_emitted,
           env.serial.opens, env.serial.bytes_sent, env.serial.bytes_received);
    free(samples);
    rtu_bench_stop(&env);
}

static void bench_rtu_idle_cpu(uint64_t timeout_ns) {
    rtu_bench_env_t env;
    /* Reply dropped: client waits on the serial read until its deadline. */
    rtu_bench_start(&env, 115200u, BH_MODBUS_SERIAL_FAULT_DROP, 1u, timeout_ns);
    bh_energy_sample_t sample = {0};
    const uint64_t wall0 = now_ns();
    const uint64_t cpu0 = cpu_ns();
    const bh_modbus_status_t st = bh_energy_monitor_poll(&env.mon, &sample);
    const uint64_t wall = now_ns() - wall0;
    const uint64_t cpu = cpu_ns() - cpu0;
    printf("{\"bench\":\"rtu_pty_idle_wait\",\"timeout_status\":%d,\"wait_us\":%" PRIu64
           ",\"cpu_us\":%" PRIu64 ",\"cpu_utilization_per_mille\":%" PRIu64
           ",\"receive_timeouts\":%" PRIu64 "}\n",
           (int)st, wall / 1000u, cpu / 1000u,
           (wall > 0u) ? (cpu * 1000u / wall) : 0u,
           env.serial.receive_timeouts);
    rtu_bench_stop(&env);
}

static void bench_rtu_recovery(uint64_t timeout_ns) {
    rtu_bench_env_t env;
    rtu_bench_start(&env, 115200u, BH_MODBUS_SERIAL_FAULT_DROP, 1u, timeout_ns);
    bh_energy_sample_t sample = {0};
    const uint64_t t0 = now_ns();
    const bh_modbus_status_t st1 = bh_energy_monitor_poll(&env.mon, &sample);
    const bh_modbus_status_t st2 = bh_energy_monitor_poll(&env.mon, &sample);
    const uint64_t dt = now_ns() - t0;
    const bh_modbus_serial_server_stats_t *stats =
        bh_modbus_serial_meter_server_stats(&env.server);
    printf("{\"bench\":\"rtu_pty_recovery\",\"first_status\":%d,\"second_status\":%d"
           ",\"recovered\":%s,\"recovery_latency_ms\":%" PRIu64
           ",\"server_requests\":%" PRIu64 ",\"fault_events\":%" PRIu64 "}\n",
           (int)st1, (int)st2,
           (st1 == BH_MODBUS_ERR_TIMEOUT && st2 == BH_MODBUS_OK) ? "true" : "false",
           dt / 1000000u, stats->requests, stats->fault_events);
    rtu_bench_stop(&env);
}

/* ---------------------------- TCP loopback -------------------------------- */

typedef struct {
    bh_modbus_meter_sim_t sim;
    bh_modbus_meter_server_t server;
    atomic_bool stop;
    pthread_t thread;
    bh_modbus_posix_t posix;
    bh_modbus_transport_t tr;
    bh_energy_monitor_t mon;
    uint16_t port;
} tcp_bench_env_t;

static void *tcp_bench_thread(void *arg) {
    tcp_bench_env_t *env = (tcp_bench_env_t *)arg;
    bh_modbus_meter_server_run(&env->server, &env->stop);
    return NULL;
}

static void tcp_bench_start(tcp_bench_env_t *env,
                            uint64_t timeout_ns,
                            bh_modbus_meter_fault_t fault,
                            uint64_t delay_ns) {
    memset(env, 0, sizeof(*env));
    bh_modbus_meter_sim_init(&env->sim, 2310u, 5000u, 4998u, 285);
    bh_modbus_meter_server_config_t scfg;
    memset(&scfg, 0, sizeof(scfg));
    scfg.port = 0u;
    scfg.fault = fault;
    scfg.fault_delay_ns = delay_ns;
    if (bh_modbus_meter_server_init(&env->server, &scfg, &env->sim, &env->port) != BH_MODBUS_OK) {
        fprintf(stderr, "bench: tcp server init failed\n");
        exit(2);
    }
    atomic_init(&env->stop, false);
    if (pthread_create(&env->thread, NULL, tcp_bench_thread, env) != 0) {
        exit(2);
    }
    bh_modbus_posix_config_t pcfg;
    memset(&pcfg, 0, sizeof(pcfg));
    pcfg.host = "127.0.0.1";
    pcfg.port = env->port;
    pcfg.connect_timeout_ns = 100000000ULL;
    pcfg.default_io_timeout_ns = timeout_ns;
    pcfg.max_connect_attempts = 1u;
    pcfg.max_reconnect_attempts = 2u;
    pcfg.retry_delay_ns = 2000000ULL;
    if (bh_modbus_posix_init(&env->posix, &pcfg) != BH_MODBUS_OK) {
        exit(2);
    }
    bh_modbus_posix_fill_transport(&env->posix, &env->tr);
    bh_energy_monitor_config_t mcfg;
    memset(&mcfg, 0, sizeof(mcfg));
    mcfg.unit_id = 1u;
    mcfg.poll_interval_ns = 100000000ULL;
    mcfg.stale_timeout_ns = 300000000ULL;
    mcfg.timeout_ns = timeout_ns;
    if (bh_energy_monitor_init(&env->mon, &mcfg, &env->tr) != BH_MODBUS_OK) {
        exit(2);
    }
}

static void tcp_bench_stop(tcp_bench_env_t *env) {
    atomic_store(&env->stop, true);
    pthread_join(env->thread, NULL);
    bh_modbus_posix_close(&env->posix);
    bh_modbus_meter_server_close(&env->server);
}

static void bench_tcp(uint64_t iterations) {
    tcp_bench_env_t env;
    tcp_bench_start(&env, 300000000ULL, BH_MODBUS_METER_FAULT_NONE, 0u);
    bh_energy_sample_t sample = {0};
    for (int i = 0; i < 5; i++) {
        (void)bh_energy_monitor_poll(&env.mon, &sample);
    }
    uint64_t *samples = calloc((size_t)iterations, sizeof(uint64_t));
    if (!samples) {
        exit(2);
    }
    lat_stats_t ls;
    memset(&ls, 0, sizeof(ls));
    for (uint64_t i = 0; i < iterations; i++) {
        const uint64_t t0 = now_ns();
        const bh_modbus_status_t st = bh_energy_monitor_poll(&env.mon, &sample);
        const uint64_t dt = now_ns() - t0;
        record_lat(&ls, samples, (size_t)iterations, st, dt);
    }
    finish_lat(&ls, samples);
    const uint64_t mean = (ls.attempts > 0u) ? (ls.total_ns / ls.attempts) : 0u;
    printf("{\"bench\":\"tcp_loopback\",\"config\":\"127.0.0.1 one request per connection\","
           "\"iterations\":%" PRIu64 ",\"successes\":%" PRIu64
           ",\"timeouts\":%" PRIu64 ",\"other_errors\":%" PRIu64
           ",\"latency_min_us\":%" PRIu64 ",\"latency_mean_us\":%" PRIu64
           ",\"latency_p95_us\":%" PRIu64 ",\"latency_max_us\":%" PRIu64
           ",\"connections\":%" PRIu64 ",\"bytes_sent\":%" PRIu64
           ",\"bytes_received\":%" PRIu64 "}\n",
           iterations, ls.successes, ls.timeouts, ls.other_errors,
           ls.min_ns / 1000u, mean / 1000u, ls.p95_ns / 1000u, ls.max_ns / 1000u,
           env.posix.connections, env.posix.bytes_sent, env.posix.bytes_received);
    free(samples);
    tcp_bench_stop(&env);
}

static void bench_tcp_idle_cpu(uint64_t timeout_ns) {
    tcp_bench_env_t env;
    /* Server delays its reply by 100 ms; the client blocks in poll(). */
    tcp_bench_start(&env, timeout_ns, BH_MODBUS_METER_FAULT_DELAY, 100000000ULL);
    bh_energy_sample_t sample = {0};
    const uint64_t wall0 = now_ns();
    const uint64_t cpu0 = cpu_ns();
    const bh_modbus_status_t st = bh_energy_monitor_poll(&env.mon, &sample);
    const uint64_t wall = now_ns() - wall0;
    const uint64_t cpu = cpu_ns() - cpu0;
    printf("{\"bench\":\"tcp_loopback_idle_wait\",\"status\":%d,\"wait_us\":%" PRIu64
           ",\"cpu_us\":%" PRIu64 ",\"cpu_utilization_per_mille\":%" PRIu64 "}\n",
           (int)st, wall / 1000u, cpu / 1000u,
           (wall > 0u) ? (cpu * 1000u / wall) : 0u);
    tcp_bench_stop(&env);
}

int main(int argc, char **argv) {
    uint64_t iterations = 50u;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--iterations") == 0 && i + 1 < argc) {
            iterations = strtoull(argv[++i], NULL, 10);
            if (iterations == 0u || iterations > 1000u) {
                fprintf(stderr, "error: --iterations must be 1..1000\n");
                return 2;
            }
        } else {
            fprintf(stderr, "usage: %s [--iterations N]\n", argv[0]);
            return 2;
        }
    }
    printf("{\"sizeof\":{\"bh_modbus_rtu_stream_t\":%zu,\"bh_modbus_rtu_event_t\":%zu,"
           "\"bh_modbus_pdu_t\":%zu,\"bh_modbus_client_t\":%zu,"
           "\"bh_energy_monitor_t\":%zu,\"bh_energy_sample_t\":%zu,"
           "\"bh_modbus_serial_posix_t\":%zu,\"bh_modbus_serial_meter_server_t\":%zu,"
           "\"bh_modbus_rtu_max_adu\":%u,\"bh_rtu_stream_event_cap\":%u}}\n",
           sizeof(bh_modbus_rtu_stream_t), sizeof(bh_modbus_rtu_event_t),
           sizeof(bh_modbus_pdu_t), sizeof(bh_modbus_client_t),
           sizeof(bh_energy_monitor_t), sizeof(bh_energy_sample_t),
           sizeof(bh_modbus_serial_posix_t), sizeof(bh_modbus_serial_meter_server_t),
           (unsigned)BH_MODBUS_RTU_MAX_ADU, (unsigned)BH_MODBUS_RTU_STREAM_EVENT_CAP);
    bench_rtu(9600u, iterations);
    bench_rtu(115200u, iterations);
    bench_rtu_idle_cpu(100000000ULL);
    bench_rtu_recovery(20000000ULL);
    bench_tcp(iterations);
    bench_tcp_idle_cpu(200000000ULL);
    return 0;
}
