#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 600
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

/* BH-PROTO-001D independent PTY serial energy monitor demonstration.
 * Starts a simulated read-only RTU meter server on a real pseudo-terminal and
 * a monitoring client that opens the PTY slave as a serial device. Exchanges
 * actual serial byte streams (RTU framing + CRC) and prints JSON or CSV. */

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
#include "modbus_serial_posix.h"

#define DEMO_CHECK(cond)                                                        \
    do {                                                                        \
        if (!(cond)) {                                                          \
            fprintf(stderr, "DEMO FAIL %s:%d: %s\\n", __FILE__, __LINE__, #cond); \
            exit(1);                                                            \
        }                                                                       \
    } while (0)

static void demo_sleep_ms(uint64_t ms) {
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000u);
    ts.tv_nsec = (long)((ms % 1000u) * 1000000u);
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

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
} demo_env_t;

static void *server_thread_main(void *arg) {
    demo_env_t *env = (demo_env_t *)arg;
    bh_modbus_serial_meter_server_run(&env->server, &env->stop);
    return NULL;
}

static void env_start(demo_env_t *env,
                      uint32_t baud,
                      bh_modbus_serial_fault_t fault,
                      uint32_t fault_at_request,
                      uint64_t timeout_ns,
                      uint64_t stale_ns) {
    memset(env, 0, sizeof(*env));
    bh_modbus_meter_sim_init(&env->sim, 2310u, 5000u, 4998u, 285);

    bh_modbus_serial_server_config_t scfg;
    memset(&scfg, 0, sizeof(scfg));
    scfg.rtu.baud_rate = baud;
    scfg.rtu.parity = BH_MODBUS_PARITY_NONE;
    scfg.rtu.stop_bits = 1u;
    scfg.unit_id = 1u;
    scfg.fault = fault;
    scfg.fault_at_request = fault_at_request;
    DEMO_CHECK(bh_modbus_serial_meter_server_init(&env->server, &scfg, &env->sim) == BH_MODBUS_OK);
    const char *slave = bh_modbus_serial_meter_server_slave_path(&env->server);
    DEMO_CHECK(slave != NULL && slave[0] == '/');

    atomic_init(&env->stop, false);
    DEMO_CHECK(pthread_create(&env->thread, NULL, server_thread_main, env) == 0);
    env->thread_started = true;

    env->rtu.baud_rate = baud;
    env->rtu.parity = BH_MODBUS_PARITY_NONE;
    env->rtu.stop_bits = 1u;

    bh_modbus_serial_config_t ccfg;
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.device_path = slave;
    ccfg.rtu = env->rtu;
    ccfg.default_io_timeout_ns = timeout_ns;
    ccfg.max_open_attempts = 2u;
    ccfg.reopen_delay_ns = 2000000ULL;
    DEMO_CHECK(bh_modbus_serial_posix_init(&env->serial, &ccfg) == BH_MODBUS_OK);
    bh_modbus_serial_posix_fill_transport(&env->serial, &env->tr);

    bh_energy_monitor_config_t mcfg;
    memset(&mcfg, 0, sizeof(mcfg));
    mcfg.unit_id = 1u;
    mcfg.poll_interval_ns = 100000000ULL;
    mcfg.stale_timeout_ns = stale_ns;
    mcfg.timeout_ns = timeout_ns;
    DEMO_CHECK(bh_energy_monitor_init_ex(&env->mon, &mcfg, BH_ENERGY_TRANSPORT_RTU,
                                         &env->rtu, &env->tr) == BH_MODBUS_OK);
}

static void env_stop(demo_env_t *env) {
    atomic_store(&env->stop, true);
    if (env->thread_started) {
        DEMO_CHECK(pthread_join(env->thread, NULL) == 0);
        env->thread_started = false;
    }
    bh_modbus_serial_posix_close(&env->serial);
    bh_modbus_serial_meter_server_close(&env->server);
}

static const char *status_name(bh_modbus_status_t st) {
    switch (st) {
        case BH_MODBUS_OK: return "OK";
        case BH_MODBUS_ERR_BAD_FRAME: return "BAD_FRAME";
        case BH_MODBUS_ERR_BAD_CRC: return "BAD_CRC";
        case BH_MODBUS_ERR_BAD_LENGTH: return "BAD_LENGTH";
        case BH_MODBUS_ERR_BAD_UNIT_ID: return "BAD_UNIT_ID";
        case BH_MODBUS_ERR_TIMEOUT: return "TIMEOUT";
        case BH_MODBUS_ERR_TRANSPORT: return "TRANSPORT";
        default: return "ERROR";
    }
}

static void print_csv_header(FILE *out) {
    fprintf(out,
            "timestamp_ns,sequence,valid,stale,quality,voltage_v,current_a,"
            "active_power_w,apparent_power_va,power_factor,frequency_hz,"
            "temperature_c,status,calc_flags,error,successful_polls,failed_polls,"
            "connection_errors\n");
}

static void print_record(FILE *out,
                         bool csv,
                         const bh_energy_monitor_t *mon,
                         const bh_energy_sample_t *s,
                         bh_modbus_status_t st) {
    const bool valid = (st == BH_MODBUS_OK) && s->valid;
    const char *err = (st != BH_MODBUS_OK) ? status_name(st)
                                           : (s->valid ? "NONE" : "INVALID_SAMPLE");
    const int32_t temp = (int32_t)s->temperature_dc;
    const char *tsign = (temp < 0) ? "-" : "";
    const uint32_t tabs = (temp < 0) ? (uint32_t)(-temp) : (uint32_t)temp;
    if (csv) {
        fprintf(out,
                "%" PRIu64 ",%" PRIu64 ",%s,%s,%u,%u.%01u,%u.%03u,%u,%u,%u.%02u,"
                "%u.%02u,%s%u.%01u,%u,%u,%s,%" PRIu64 ",%" PRIu64 ",%" PRIu64 "\n",
                s->timestamp_ns, s->sequence, valid ? "true" : "false",
                s->stale ? "true" : "false", s->quality,
                (unsigned)(s->voltage_dv / 10u), (unsigned)(s->voltage_dv % 10u),
                (unsigned)(s->current_ma / 1000u), (unsigned)(s->current_ma % 1000u),
                (unsigned)s->active_power_w, (unsigned)s->apparent_power_va,
                (unsigned)(s->power_factor_centi / 100u),
                (unsigned)(s->power_factor_centi % 100u),
                (unsigned)(s->frequency_chz / 100u), (unsigned)(s->frequency_chz % 100u),
                tsign, tabs / 10u, tabs % 10u,
                (unsigned)s->status, (unsigned)s->calc_flags, err,
                mon->successful_polls, mon->failed_polls, mon->connection_errors);
        return;
    }
    fprintf(out,
            "{\"type\":\"measurement\",\"transport\":\"rtu\",\"timestamp_ns\":%" PRIu64
            ",\"sequence\":%" PRIu64 ",\"valid\":%s,\"stale\":%s,\"quality\":%u,"
            "\"voltage_v\":%u.%01u,\"current_a\":%u.%03u,\"active_power_w\":%u,"
            "\"apparent_power_va\":%u,\"power_factor\":%u.%02u,"
            "\"frequency_hz\":%u.%02u,\"temperature_c\":%s%u.%01u,"
            "\"status\":%u,\"calc_flags\":%u,\"error\":\"%s\","
            "\"successful_polls\":%" PRIu64 ",\"failed_polls\":%" PRIu64
            ",\"connection_errors\":%" PRIu64 "}\n",
            s->timestamp_ns, s->sequence, valid ? "true" : "false",
            s->stale ? "true" : "false", s->quality,
            (unsigned)(s->voltage_dv / 10u), (unsigned)(s->voltage_dv % 10u),
            (unsigned)(s->current_ma / 1000u), (unsigned)(s->current_ma % 1000u),
            (unsigned)s->active_power_w, (unsigned)s->apparent_power_va,
            (unsigned)(s->power_factor_centi / 100u),
            (unsigned)(s->power_factor_centi % 100u),
            (unsigned)(s->frequency_chz / 100u), (unsigned)(s->frequency_chz % 100u),
            tsign, tabs / 10u, tabs % 10u,
            (unsigned)s->status, (unsigned)s->calc_flags, err,
            mon->successful_polls, mon->failed_polls, mon->connection_errors);
}

static void print_summary(FILE *out, bool csv, const char *name, bool pass, const char *extra) {
    if (csv) {
        fprintf(out, "# %s,%s,%s\n", name, pass ? "PASS" : "FAIL", extra);
        return;
    }
    fprintf(out, "{\"type\":\"scenario\",\"scenario\":\"%s\",\"result\":\"%s\",%s}\n",
            name, pass ? "PASS" : "FAIL", extra);
}

static int scenario_mode(bool csv, uint32_t baud) {
    demo_env_t env;
    /* Second request is dropped: demonstrates communication failure/timeout,
     * stale detection during the outage, then recovery on the third poll. */
    env_start(&env, baud, BH_MODBUS_SERIAL_FAULT_DROP, 2u, 120000000ULL, 80000000ULL);
    if (csv) {
        print_csv_header(stdout);
        fflush(stdout);
    }

    bh_energy_sample_t sample = {0};
    bh_modbus_status_t st = bh_energy_monitor_poll(&env.mon, &sample);
    DEMO_CHECK(st == BH_MODBUS_OK && sample.valid && !sample.stale && sample.sequence == 1u);
    DEMO_CHECK(sample.voltage_dv == 2310u && sample.current_ma == 5000u);
    DEMO_CHECK(sample.active_power_w == 1131u && sample.apparent_power_va == 1155u);
    DEMO_CHECK(sample.power_factor_centi == 98u && sample.frequency_chz == 4998u);
    DEMO_CHECK(sample.temperature_dc == 285);
    print_record(stdout, csv, &env.mon, &sample, st);
    fflush(stdout);

    /* Communication failure: server drops reply, client times out. */
    st = bh_energy_monitor_poll(&env.mon, &sample);
    DEMO_CHECK(st == BH_MODBUS_ERR_TIMEOUT);
    DEMO_CHECK(!sample.valid && env.mon.failed_polls == 1u && env.mon.connection_errors == 1u);
    print_record(stdout, csv, &env.mon, &sample, st);
    fflush(stdout);

    /* Stale detection: last known sample is older than stale_timeout. */
    demo_sleep_ms(30u);
    bh_energy_sample_t stale_sample = {0};
    const uint64_t now = bh_modbus_serial_posix_now_ns();
    DEMO_CHECK(bh_energy_monitor_last_sample(&env.mon, now, &stale_sample));
    DEMO_CHECK(stale_sample.stale && !stale_sample.valid);
    DEMO_CHECK((stale_sample.quality & BH_ENERGY_QUALITY_STALE) != 0u);
    print_record(stdout, csv, &env.mon, &stale_sample, BH_MODBUS_OK);
    fflush(stdout);

    /* Recovery: third poll receives a valid frame on the same serial line. */
    st = bh_energy_monitor_poll(&env.mon, &sample);
    DEMO_CHECK(st == BH_MODBUS_OK && sample.valid && !sample.stale && sample.sequence == 2u);
    print_record(stdout, csv, &env.mon, &sample, st);
    fflush(stdout);

    const bh_modbus_serial_server_stats_t *stats =
        bh_modbus_serial_meter_server_stats(&env.server);
    DEMO_CHECK(stats->requests >= 3u && stats->fault_events == 1u);
    DEMO_CHECK(env.serial.opens == 1u && env.serial.bytes_sent == 24u);
    char extra[256];
    snprintf(extra, sizeof(extra),
             "\"transport\":\"rtu\",\"baud\":%u,\"bytes_sent\":%" PRIu64
             ",\"bytes_received\":%" PRIu64 ",\"server_requests\":%" PRIu64
             ",\"fault_events\":%" PRIu64 ",\"stale_detected\":true,"
             "\"recovered\":true,\"successful_polls\":%" PRIu64 ",\"failed_polls\":%" PRIu64,
             (unsigned)baud, env.serial.bytes_sent, env.serial.bytes_received,
             stats->requests, stats->fault_events, env.mon.successful_polls,
             env.mon.failed_polls);
    print_summary(stdout, csv, "pty_serial_energy_monitor", true, extra);
    env_stop(&env);
    printf("%s\n", csv ? "# PASS: modbus_serial_demo" : "\"PASS: modbus_serial_demo\"");
    return 0;
}

static int serve_mode(int argc, char **argv) {
    uint64_t max_requests = 0u;
    uint32_t baud = 9600u;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--max-requests") == 0 && i + 1 < argc) {
            max_requests = strtoull(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--baud") == 0 && i + 1 < argc) {
            baud = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else {
            fprintf(stderr, "error: unknown serve option %s\n", argv[i]);
            return 2;
        }
    }
    bh_modbus_meter_sim_t sim;
    bh_modbus_meter_sim_init(&sim, 2310u, 5000u, 4998u, 285);
    bh_modbus_serial_server_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.rtu.baud_rate = baud;
    cfg.rtu.parity = BH_MODBUS_PARITY_NONE;
    cfg.rtu.stop_bits = 1u;
    cfg.unit_id = 1u;
    cfg.fault = BH_MODBUS_SERIAL_FAULT_NONE;
    cfg.max_requests = max_requests;
    bh_modbus_serial_meter_server_t server;
    if (bh_modbus_serial_meter_server_init(&server, &cfg, &sim) != BH_MODBUS_OK) {
        fprintf(stderr, "error: serial server init failed\n");
        return 1;
    }
    printf("SLAVE %s\n", bh_modbus_serial_meter_server_slave_path(&server));
    fflush(stdout);
    atomic_bool stop;
    atomic_init(&stop, false);
    bh_modbus_serial_meter_server_run(&server, &stop);
    bh_modbus_serial_meter_server_close(&server);
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "serve") == 0) {
        return serve_mode(argc, argv);
    }
    if (argc > 1 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
        printf("Usage: modbus_serial_demo [--format json|csv] [--baud RATE]\n"
               "       modbus_serial_demo serve [--max-requests N] [--baud RATE]\n");
        return 0;
    }
    const char *format = "json";
    uint32_t baud = 9600u;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--format") == 0 && i + 1 < argc) {
            format = argv[++i];
            if (strcmp(format, "json") != 0 && strcmp(format, "csv") != 0) {
                fprintf(stderr, "error: --format must be json or csv\n");
                return 2;
            }
        } else if (strcmp(argv[i], "--baud") == 0 && i + 1 < argc) {
            baud = (uint32_t)strtoul(argv[++i], NULL, 10);
            if (baud == 0u) {
                fprintf(stderr, "error: invalid --baud\n");
                return 2;
            }
        } else {
            fprintf(stderr, "error: unknown option %s\n", argv[i]);
            return 2;
        }
    }
    return scenario_mode(strcmp(format, "csv") == 0, baud);
}
