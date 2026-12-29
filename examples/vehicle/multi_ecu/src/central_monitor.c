#include "automotive_demo/multi_ecu.h"

#include <string.h>

bh_status_t bh_ev_central_monitor_init(bh_ev_central_monitor_t *mon,
                                       const bh_can_transport_ops_t *transport,
                                       void *transport_ctx,
                                       uint8_t controller_id,
                                       uint64_t freshness_limit_us) {
    if (!mon) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    memset(mon, 0, sizeof(*mon));
    mon->freshness_limit_us = freshness_limit_us ? freshness_limit_us : 100000ULL;

    bh_status_t st = bh_can_client_init(&mon->client, transport, transport_ctx,
                                        mon->rx_ring, BH_EV_MONITOR_RX_RING_CAP, 100U);
    if (st != BH_OK) {
        return st;
    }
    st = bh_can_client_connect(&mon->client);
    if (st != BH_OK) {
        return st;
    }
    st = bh_can_client_register(&mon->client);
    if (st != BH_OK) {
        return st;
    }
    st = bh_can_client_select_controller(&mon->client, controller_id);
    if (st != BH_OK) {
        return st;
    }

    can_filter_t f_bat = { .id = BH_EV_CAN_ID_BATTERY, .mask = 0x7FFU };
    can_filter_t f_mot = { .id = BH_EV_CAN_ID_MOTOR, .mask = 0x7FFU };
    can_filter_t f_thm = { .id = BH_EV_CAN_ID_THERMAL, .mask = 0x7FFU };
    (void)bh_can_client_subscribe(&mon->client, &f_bat);
    (void)bh_can_client_subscribe(&mon->client, &f_mot);
    (void)bh_can_client_subscribe(&mon->client, &f_thm);

    st = bh_vehicle_signal_catalogue_init(&mon->catalogue,
                                          bh_vehicle_signal_generated_definitions,
                                          bh_vehicle_signal_generated_definition_count);
    if (st != BH_OK) {
        return st;
    }
    st = bh_vehicle_signal_store_init(&mon->store, &mon->catalogue,
                                      mon->samples, BH_VEHICLE_GENERATED_SIGNAL_COUNT);
    if (st != BH_OK) {
        return st;
    }
    mon->health = BH_EV_HEALTH_DEGRADED_MISSING;
    return BH_OK;
}

bh_status_t bh_ev_central_monitor_process_rx(bh_ev_central_monitor_t *mon,
                                             uint64_t now_us) {
    if (!mon) {
        return BH_ERR_INVALID_ARGUMENT;
    }

    bh_can_ctrl_state_t ctrl_state = BH_CAN_CTRL_STOPPED;
    if (bh_can_client_query_state(&mon->client, &ctrl_state) == BH_OK) {
        if (ctrl_state == BH_CAN_CTRL_BUS_OFF) {
            mon->bus_off_events++;
        }
    }

    bh_can_client_stats_t cstats;
    bh_can_client_get_client_stats(&mon->client, &cstats);
    mon->queue_overflows = cstats.rx_drops_overflow;

    can_frame_t frame;
    uint64_t rx_ts = 0U;
    while (bh_can_client_recv(&mon->client, &frame, &rx_ts) == BH_OK) {
        mon->frames_received++;
        uint64_t eff_ts = rx_ts ? rx_ts : now_us;

        if ((frame.id == BH_EV_CAN_ID_BATTERY ||
             frame.id == BH_EV_CAN_ID_MOTOR ||
             frame.id == BH_EV_CAN_ID_THERMAL) &&
            frame.data_len != 8U) {
            mon->malformed_frames++;
            continue;
        }

        if (frame.id == BH_EV_CAN_ID_BATTERY) {
            uint8_t seq = (uint8_t)((frame.data[7] >> 4U) & 0x0FU);
            if (mon->have_battery_seq) {
                uint8_t expected = (uint8_t)((mon->last_battery_seq + 1U) & 0x0FU);
                if (seq == mon->last_battery_seq || seq != expected) {
                    mon->duplicate_or_ooo_frames++;
                }
            }
            mon->last_battery_seq = seq;
            mon->have_battery_seq = true;
            mon->battery_seen = true;
            mon->last_rx_battery_us = eff_ts;
        } else if (frame.id == BH_EV_CAN_ID_MOTOR) {
            mon->motor_seen = true;
            mon->last_rx_motor_us = eff_ts;
        } else if (frame.id == BH_EV_CAN_ID_THERMAL) {
            mon->thermal_seen = true;
            mon->last_rx_thermal_us = eff_ts;
        }

        if (bh_vehicle_signal_decode_frame(&mon->catalogue, &mon->store,
                                           &frame, eff_ts) == BH_OK) {
            mon->signals_decoded++;
        } else {
            mon->malformed_frames++;
        }
    }

    (void)bh_ev_central_monitor_evaluate_health(mon, now_us);
    return BH_OK;
}

bh_ev_monitor_health_t bh_ev_central_monitor_evaluate_health(
    bh_ev_central_monitor_t *mon,
    uint64_t now_us) {
    if (!mon) {
        return BH_EV_HEALTH_DEGRADED_MISSING;
    }
    bh_can_ctrl_state_t ctrl_state = BH_CAN_CTRL_STOPPED;
    if (bh_can_client_query_state(&mon->client, &ctrl_state) == BH_OK &&
        ctrl_state == BH_CAN_CTRL_BUS_OFF) {
        mon->health = BH_EV_HEALTH_FAULT_BUS_OFF;
        return mon->health;
    }
    if (mon->malformed_frames > 0U) {
        mon->health = BH_EV_HEALTH_FAULT_MALFORMED;
        return mon->health;
    }
    if (mon->queue_overflows > 0U) {
        mon->health = BH_EV_HEALTH_FAULT_OVERFLOW;
        return mon->health;
    }
    if (!mon->battery_seen || !mon->motor_seen || !mon->thermal_seen) {
        mon->health = BH_EV_HEALTH_DEGRADED_MISSING;
        return mon->health;
    }
    if ((now_us - mon->last_rx_battery_us) > mon->freshness_limit_us ||
        (now_us - mon->last_rx_motor_us) > mon->freshness_limit_us ||
        (now_us - mon->last_rx_thermal_us) > mon->freshness_limit_us) {
        mon->health = BH_EV_HEALTH_DEGRADED_STALE;
        return mon->health;
    }
    mon->health = BH_EV_HEALTH_OK;
    return mon->health;
}

static size_t append_str(char *buf, size_t cap, size_t pos, const char *s) {
    while (*s && (pos + 1U) < cap) {
        buf[pos++] = *s++;
    }
    return pos;
}

static size_t append_u64(char *buf, size_t cap, size_t pos, uint64_t val) {
    char tmp[24];
    size_t n = 0U;
    if (val == 0ULL) {
        tmp[n++] = '0';
    } else {
        while (val > 0ULL && n < sizeof(tmp)) {
            tmp[n++] = (char)('0' + (val % 10ULL));
            val /= 10ULL;
        }
    }
    while (n > 0U && (pos + 1U) < cap) {
        buf[pos++] = tmp[--n];
    }
    return pos;
}

size_t bh_ev_central_monitor_format_json(const bh_ev_central_monitor_t *mon,
                                         uint64_t now_us,
                                         char *out_buf,
                                         size_t out_cap) {
    if (!mon || !out_buf || out_cap == 0U) {
        return 0U;
    }
    static const char *const kHealthNames[] = {
        "OK",
        "DEGRADED_MISSING",
        "DEGRADED_STALE",
        "FAULT_MALFORMED",
        "FAULT_BUS_OFF",
        "FAULT_OVERFLOW"
    };
    const char *hname = (mon->health <= BH_EV_HEALTH_FAULT_OVERFLOW)
                            ? kHealthNames[mon->health]
                            : "UNKNOWN";

    size_t p = 0U;
    p = append_str(out_buf, out_cap, p, "{\"simulated\":true,\"read_only\":true,\"health\":\"");
    p = append_str(out_buf, out_cap, p, hname);
    p = append_str(out_buf, out_cap, p, "\",\"now_us\":");
    p = append_u64(out_buf, out_cap, p, now_us);
    p = append_str(out_buf, out_cap, p, ",\"frames_received\":");
    p = append_u64(out_buf, out_cap, p, mon->frames_received);
    p = append_str(out_buf, out_cap, p, ",\"signals_decoded\":");
    p = append_u64(out_buf, out_cap, p, mon->signals_decoded);
    p = append_str(out_buf, out_cap, p, ",\"malformed_frames\":");
    p = append_u64(out_buf, out_cap, p, mon->malformed_frames);
    p = append_str(out_buf, out_cap, p, ",\"queue_overflows\":");
    p = append_u64(out_buf, out_cap, p, mon->queue_overflows);
    p = append_str(out_buf, out_cap, p, ",\"bus_off_events\":");
    p = append_u64(out_buf, out_cap, p, mon->bus_off_events);
    p = append_str(out_buf, out_cap, p, ",\"duplicate_or_ooo_frames\":");
    p = append_u64(out_buf, out_cap, p, mon->duplicate_or_ooo_frames);
    p = append_str(out_buf, out_cap, p, "}");
    out_buf[p] = '\0';
    return p;
}
