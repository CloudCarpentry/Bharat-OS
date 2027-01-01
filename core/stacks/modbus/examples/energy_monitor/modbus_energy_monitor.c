#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <errno.h>
#include <inttypes.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bharat/stacks/modbus/energy_monitor.h"
#include "modbus_serial_posix.h"
#include "modbus_tcp_posix.h"

static volatile sig_atomic_t g_stop = 0;

static void on_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

typedef struct {
    const char *host;
    uint16_t port;
    uint8_t unit_id;
    uint64_t interval_ms;
    uint64_t count;
    uint64_t timeout_ms;
    uint64_t stale_ms;
    uint64_t reconnect_attempts;
    uint64_t retry_ms;
    const char *format;
    const char *transport;
    const char *device;
    uint32_t baud;
    const char *parity;
    uint8_t stop_bits;
} cli_options_t;

static void usage(FILE *out) {
    fprintf(out,
            "Usage: modbus_energy_monitor [options]\n"
            "  --host ADDR           Loopback address (default 127.0.0.1)\n"
            "  --port PORT           Modbus TCP port (default 1502)\n"
            "  --unit ID             Modbus unit id (default 1)\n"
            "  --interval-ms MS      Polling interval (default 1000)\n"
            "  --count N             Number of polls, 0 = until signal (default 1)\n"
            "  --timeout-ms MS       Per-transaction timeout (default 500)\n"
            "  --stale-ms MS         Stale timeout (default 3 x interval)\n"
            "  --reconnect N         Bounded reconnect attempts (default 2)\n"
            "  --retry-ms MS         Delay between reconnect attempts (default 50)\n"
            "  --format json|csv     Output format (default json, NDJSON lines)\n"
            "  --transport tcp|rtu   Modbus transport (default tcp)\n"
            "  --device PATH         Serial device/PTY slave (required for rtu)\n"
            "  --baud RATE           RTU baud rate (default 9600)\n"
            "  --parity none|odd|even RTU parity (default none)\n"
            "  --stop-bits 1|2       RTU stop bits (default 1)\n"
            "  --help                Show this help\n");
}

static bool parse_u64(const char *text, uint64_t *out) {
    if (!text || !out || text[0] == '\0') {
        return false;
    }
    errno = 0;
    char *end = NULL;
    const unsigned long long v = strtoull(text, &end, 10);
    if (errno != 0 || !end || *end != '\0') {
        return false;
    }
    *out = (uint64_t)v;
    return true;
}

static const char *status_name(bh_modbus_status_t st) {
    switch (st) {
        case BH_MODBUS_OK: return "OK";
        case BH_MODBUS_ERR_INVALID_ARG: return "INVALID_ARG";
        case BH_MODBUS_ERR_BAD_FRAME: return "BAD_FRAME";
        case BH_MODBUS_ERR_BAD_CRC: return "BAD_CRC";
        case BH_MODBUS_ERR_BAD_LENGTH: return "BAD_LENGTH";
        case BH_MODBUS_ERR_BAD_PROTO_ID: return "BAD_PROTO_ID";
        case BH_MODBUS_ERR_BAD_UNIT_ID: return "BAD_UNIT_ID";
        case BH_MODBUS_ERR_BAD_TX_ID: return "BAD_TX_ID";
        case BH_MODBUS_ERR_TIMEOUT: return "TIMEOUT";
        case BH_MODBUS_ERR_TRANSPORT: return "TRANSPORT";
        case BH_MODBUS_ERR_EXCEPTION: return "EXCEPTION";
        case BH_MODBUS_ERR_READ_ONLY: return "READ_ONLY";
        case BH_MODBUS_ERR_BUFFER_TOO_SMALL: return "BUFFER_TOO_SMALL";
        case BH_MODBUS_ERR_STREAM_FAULT: return "STREAM_FAULT";
        case BH_MODBUS_ERR_SESSION_FAULT: return "SESSION_FAULT";
        default: return "UNKNOWN";
    }
}

static void print_csv_header(FILE *out) {
    fprintf(out,
            "timestamp_ns,sequence,valid,stale,quality,voltage_v,current_a,"
            "active_power_w,apparent_power_va,power_factor,frequency_hz,"
            "temperature_c,status,calc_flags,error,successful_polls,failed_polls,"
            "connection_errors\n");
}

static void print_record_json(FILE *out,
                              const bh_energy_monitor_t *mon,
                              const bh_energy_sample_t *s,
                              bh_modbus_status_t st) {
    const bool valid = (st == BH_MODBUS_OK) && s->valid;
    const char *err = "NONE";
    if (st != BH_MODBUS_OK) {
        err = status_name(st);
    } else if (!s->valid) {
        err = "INVALID_SAMPLE";
    }
    const int32_t temp = (int32_t)s->temperature_dc;
    const char *tsign = (temp < 0) ? "-" : "";
    const uint32_t tabs = (temp < 0) ? (uint32_t)(-temp) : (uint32_t)temp;
    fprintf(out,
            "{\"type\":\"measurement\",\"timestamp_ns\":%" PRIu64
            ",\"sequence\":%" PRIu64 ",\"valid\":%s,\"stale\":%s,\"quality\":%u,"
            "\"voltage_v\":%u.%01u,\"current_a\":%u.%03u,\"active_power_w\":%u,"
            "\"apparent_power_va\":%u,\"power_factor\":%u.%02u,"
            "\"frequency_hz\":%u.%02u,\"temperature_c\":%s%u.%01u,"
            "\"status\":%u,\"calc_flags\":%u,\"error\":\"%s\","
            "\"successful_polls\":%" PRIu64 ",\"failed_polls\":%" PRIu64
            ",\"connection_errors\":%" PRIu64 ",\"validation_failures\":%" PRIu64 "}\n",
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
            mon->successful_polls, mon->failed_polls, mon->connection_errors,
            mon->validation_failures);
}

static void print_record_csv(FILE *out,
                             const bh_energy_monitor_t *mon,
                             const bh_energy_sample_t *s,
                             bh_modbus_status_t st) {
    const bool valid = (st == BH_MODBUS_OK) && s->valid;
    const char *err = "NONE";
    if (st != BH_MODBUS_OK) {
        err = status_name(st);
    } else if (!s->valid) {
        err = "INVALID_SAMPLE";
    }
    const int32_t temp = (int32_t)s->temperature_dc;
    const char *tsign = (temp < 0) ? "-" : "";
    const uint32_t tabs = (temp < 0) ? (uint32_t)(-temp) : (uint32_t)temp;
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
}

static void sleep_until_ns(uint64_t deadline_ns) {
    struct timespec ts;
    ts.tv_sec = (time_t)(deadline_ns / 1000000000ULL);
    ts.tv_nsec = (long)(deadline_ns % 1000000000ULL);
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR) {
        if (g_stop) {
            return;
        }
    }
}

int main(int argc, char **argv) {
    cli_options_t opt;
    opt.host = "127.0.0.1";
    opt.port = 1502u;
    opt.unit_id = 1u;
    opt.interval_ms = 1000u;
    opt.count = 1u;
    opt.timeout_ms = 500u;
    opt.stale_ms = 0u;
    opt.reconnect_attempts = 2u;
    opt.retry_ms = 50u;
    opt.format = "json";
    opt.transport = "tcp";
    opt.device = NULL;
    opt.baud = 9600u;
    opt.parity = "none";
    opt.stop_bits = 1u;

    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            usage(stdout);
            return 0;
        }
        if (i + 1 >= argc) {
            fprintf(stderr, "error: missing value for %s\n", arg);
            usage(stderr);
            return 2;
        }
        const char *val = argv[++i];
        uint64_t num = 0u;
        if (strcmp(arg, "--host") == 0) {
            opt.host = val;
        } else if (strcmp(arg, "--format") == 0) {
            if (strcmp(val, "json") != 0 && strcmp(val, "csv") != 0) {
                fprintf(stderr, "error: --format must be json or csv\n");
                return 2;
            }
            opt.format = val;
        } else if (strcmp(arg, "--port") == 0) {
            if (!parse_u64(val, &num) || num == 0u || num > 65535u) {
                fprintf(stderr, "error: --port must be 1..65535\n");
                return 2;
            }
            opt.port = (uint16_t)num;
        } else if (strcmp(arg, "--unit") == 0) {
            if (!parse_u64(val, &num) || num == 0u || num > 255u) {
                fprintf(stderr, "error: --unit must be 1..255\n");
                return 2;
            }
            opt.unit_id = (uint8_t)num;
        } else if (strcmp(arg, "--interval-ms") == 0) {
            if (!parse_u64(val, &num) || num == 0u) {
                fprintf(stderr, "error: --interval-ms must be > 0\n");
                return 2;
            }
            opt.interval_ms = num;
        } else if (strcmp(arg, "--count") == 0) {
            if (!parse_u64(val, &num)) {
                fprintf(stderr, "error: invalid --count\n");
                return 2;
            }
            opt.count = num;
        } else if (strcmp(arg, "--timeout-ms") == 0) {
            if (!parse_u64(val, &num) || num == 0u) {
                fprintf(stderr, "error: --timeout-ms must be > 0\n");
                return 2;
            }
            opt.timeout_ms = num;
        } else if (strcmp(arg, "--stale-ms") == 0) {
            if (!parse_u64(val, &num)) {
                fprintf(stderr, "error: invalid --stale-ms\n");
                return 2;
            }
            opt.stale_ms = num;
        } else if (strcmp(arg, "--reconnect") == 0) {
            if (!parse_u64(val, &num) || num > 100u) {
                fprintf(stderr, "error: --reconnect must be 0..100\n");
                return 2;
            }
            opt.reconnect_attempts = num;
        } else if (strcmp(arg, "--retry-ms") == 0) {
            if (!parse_u64(val, &num)) {
                fprintf(stderr, "error: invalid --retry-ms\n");
                return 2;
            }
            opt.retry_ms = num;
        } else if (strcmp(arg, "--transport") == 0) {
            if (strcmp(val, "tcp") != 0 && strcmp(val, "rtu") != 0) {
                fprintf(stderr, "error: --transport must be tcp or rtu\n");
                return 2;
            }
            opt.transport = val;
        } else if (strcmp(arg, "--device") == 0) {
            opt.device = val;
        } else if (strcmp(arg, "--baud") == 0) {
            if (!parse_u64(val, &num) || num == 0u || num > BH_MODBUS_RTU_MAX_BAUD) {
                fprintf(stderr, "error: --baud must be 1..%u\n", (unsigned)BH_MODBUS_RTU_MAX_BAUD);
                return 2;
            }
            opt.baud = (uint32_t)num;
        } else if (strcmp(arg, "--parity") == 0) {
            if (strcmp(val, "none") != 0 && strcmp(val, "odd") != 0 &&
                strcmp(val, "even") != 0) {
                fprintf(stderr, "error: --parity must be none, odd or even\n");
                return 2;
            }
            opt.parity = val;
        } else if (strcmp(arg, "--stop-bits") == 0) {
            if (!parse_u64(val, &num) || (num != 1u && num != 2u)) {
                fprintf(stderr, "error: --stop-bits must be 1 or 2\n");
                return 2;
            }
            opt.stop_bits = (uint8_t)num;
        } else {
            fprintf(stderr, "error: unknown option %s\n", arg);
            usage(stderr);
            return 2;
        }
    }

    const bool use_rtu = (strcmp(opt.transport, "rtu") == 0);
    bh_modbus_posix_t posix;
    bh_modbus_serial_posix_t serial;
    bh_modbus_transport_t tr;
    bh_modbus_rtu_config_t rtu_cfg;
    memset(&rtu_cfg, 0, sizeof(rtu_cfg));
    if (use_rtu) {
        if (!opt.device || opt.device[0] == '\0') {
            fprintf(stderr, "error: --device is required for --transport rtu\n");
            return 2;
        }
        rtu_cfg.baud_rate = opt.baud;
        rtu_cfg.parity = (strcmp(opt.parity, "odd") == 0)
                             ? BH_MODBUS_PARITY_ODD
                             : (strcmp(opt.parity, "even") == 0
                                    ? BH_MODBUS_PARITY_EVEN
                                    : BH_MODBUS_PARITY_NONE);
        rtu_cfg.stop_bits = opt.stop_bits;
        bh_modbus_serial_config_t scfg;
        memset(&scfg, 0, sizeof(scfg));
        scfg.device_path = opt.device;
        scfg.rtu = rtu_cfg;
        scfg.default_io_timeout_ns = opt.timeout_ms * 1000000ULL;
        scfg.max_open_attempts = (uint32_t)(1u + opt.reconnect_attempts);
        scfg.reopen_delay_ns = opt.retry_ms * 1000000ULL;
        const bh_modbus_status_t sst = bh_modbus_serial_posix_init(&serial, &scfg);
        if (sst != BH_MODBUS_OK) {
            fprintf(stderr, "error: serial transport init failed: %s\n", status_name(sst));
            return 2;
        }
        bh_modbus_serial_posix_fill_transport(&serial, &tr);
    } else {
        bh_modbus_posix_config_t pcfg;
        memset(&pcfg, 0, sizeof(pcfg));
        pcfg.host = opt.host;
        pcfg.port = opt.port;
        pcfg.connect_timeout_ns = opt.timeout_ms * 1000000ULL;
        pcfg.default_io_timeout_ns = opt.timeout_ms * 1000000ULL;
        pcfg.max_connect_attempts = 1u;
        pcfg.max_reconnect_attempts = (uint32_t)opt.reconnect_attempts;
        pcfg.retry_delay_ns = opt.retry_ms * 1000000ULL;
        pcfg.allow_non_loopback = false;
        const bh_modbus_status_t pst = bh_modbus_posix_init(&posix, &pcfg);
        if (pst != BH_MODBUS_OK) {
            fprintf(stderr, "error: transport init failed: %s\n",
                    bh_modbus_posix_error_name(bh_modbus_posix_last_error(&posix)));
            return 2;
        }
        bh_modbus_posix_fill_transport(&posix, &tr);
    }

    bh_energy_monitor_config_t mcfg;
    mcfg.unit_id = opt.unit_id;
    mcfg.poll_interval_ns = opt.interval_ms * 1000000ULL;
    mcfg.stale_timeout_ns = opt.stale_ms * 1000000ULL;
    mcfg.timeout_ns = opt.timeout_ms * 1000000ULL;
    bh_energy_monitor_t mon;
    const bh_modbus_status_t mst = use_rtu
        ? bh_energy_monitor_init_ex(&mon, &mcfg, BH_ENERGY_TRANSPORT_RTU, &rtu_cfg, &tr)
        : bh_energy_monitor_init_ex(&mon, &mcfg, BH_ENERGY_TRANSPORT_TCP, NULL, &tr);
    if (mst != BH_MODBUS_OK) {
        fprintf(stderr, "error: monitor init failed: %s\n", status_name(mst));
        if (use_rtu) {
            bh_modbus_serial_posix_close(&serial);
        } else {
            bh_modbus_posix_close(&posix);
        }
        return 2;
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    const bool csv = (strcmp(opt.format, "csv") == 0);
    if (csv) {
        print_csv_header(stdout);
        fflush(stdout);
    }

    uint64_t next_poll_ns = bh_modbus_posix_now_ns();
    uint64_t failures = 0u;
    uint64_t polled = 0u;
    while (!g_stop && (opt.count == 0u || polled < opt.count)) {
        if (polled > 0u) {
            sleep_until_ns(next_poll_ns);
            if (g_stop) {
                break;
            }
        }
        bh_energy_sample_t sample = {0};
        const bh_modbus_status_t st = bh_energy_monitor_poll(&mon, &sample);
        if (st != BH_MODBUS_OK || !sample.valid) {
            failures++;
        }
        if (csv) {
            print_record_csv(stdout, &mon, &sample, st);
        } else {
            print_record_json(stdout, &mon, &sample, st);
        }
        fflush(stdout);
        polled++;
        next_poll_ns += opt.interval_ms * 1000000ULL;
        const uint64_t now = bh_modbus_posix_now_ns();
        if (next_poll_ns <= now) {
            next_poll_ns = now + opt.interval_ms * 1000000ULL;
        }
    }

    if (use_rtu) {
        bh_modbus_serial_posix_close(&serial);
    } else {
        bh_modbus_posix_close(&posix);
    }
    return (failures == 0u) ? 0 : 1;
}
