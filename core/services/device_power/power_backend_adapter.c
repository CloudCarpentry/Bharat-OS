#include "power_backend_adapter.h"
#include <string.h>

static uint32_t required_cap_for_op(bh_pwr_opcode_t op) {
    switch (op) {
        case BH_PWR_OP_GET_CAPABILITIES:
        case BH_PWR_OP_GET_BATTERY_INFO:
        case BH_PWR_OP_GET_CHARGER_INFO:
        case BH_PWR_OP_GET_THERMAL_INFO:
        case BH_PWR_OP_GET_THERMAL_SUMMARY:
        case BH_PWR_OP_GET_THERMAL_ZONE:
        case BH_PWR_OP_GET_POWER_STATUS:
        case BH_PWR_OP_POLL_EVENT:
            return BH_PWR_CAP_READ_TELEMETRY;
        case BH_PWR_OP_SET_CHARGING_POLICY:
            return BH_PWR_CAP_CHARGING_POLICY;
        case BH_PWR_OP_SET_POWER_PROFILE:
            return BH_PWR_CAP_SET_PROFILE;
        case BH_PWR_OP_REQUEST_SUSPEND:
        case BH_PWR_OP_SIGNAL_WAKE:
        case BH_PWR_OP_ACQUIRE_WAKE_LOCK:
        case BH_PWR_OP_RELEASE_WAKE_LOCK:
            return BH_PWR_CAP_SUSPEND_CONTROL;
        case BH_PWR_OP_SIM_INJECT:
            return BH_PWR_CAP_INJECT_SIM;
        default:
            return 0xFFFFFFFFU;
    }
}

void bh_dev_pwr_service_init(bh_dev_pwr_service_t *svc,
                             const bh_power_backend_t *backend,
                             const bh_battery_monitor_cfg_t *bat_cfg,
                             const bh_thermal_zone_cfg_t therm_cfgs[BH_THERMAL_MAX_ZONES]) {
    if (!svc) {
        return;
    }
    memset(svc, 0, sizeof(*svc));
    svc->backend = backend;
    bh_battery_monitor_init(&svc->battery_mon, bat_cfg);
    bh_charging_policy_init(&svc->charging_pol);
    bh_power_event_queue_init(&svc->events);
    bh_thermal_policy_svc_init(&svc->thermal_svc, therm_cfgs);

    uint32_t wake_mask = (1U << BH_WAKE_SRC_POWER_BUTTON) |
                         (1U << BH_WAKE_SRC_RTC_TIMER) |
                         (1U << BH_WAKE_SRC_CHARGER) |
                         (1U << BH_WAKE_SRC_USER_INPUT);
    if (backend && backend->ops && backend->ops->get_capabilities) {
        bh_power_capabilities_v1_t caps;
        if (backend->ops->get_capabilities(backend->ctx, &caps) == BH_PWR_OK) {
            wake_mask = caps.supported_wake_sources_mask;
        }
    }
    bh_power_state_init(&svc->state_sm, wake_mask);
}

bh_pwr_status_t bh_dev_pwr_acl_grant_identity(bh_dev_pwr_service_t *svc,
                                              uint32_t pid,
                                              uint64_t process_object_id,
                                              uint64_t boot_session_id,
                                              uint32_t cap_mask) {
    if (!svc || pid == 0U) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    int32_t free_idx = -1;
    for (uint32_t i = 0U; i < BH_DEV_PWR_MAX_ACLS; ++i) {
        if (svc->acls[i].active && svc->acls[i].pid == pid) {
            svc->acls[i].cap_mask = cap_mask;
            svc->acls[i].process_object_id = process_object_id;
            svc->acls[i].boot_session_id = boot_session_id;
            return BH_PWR_OK;
        }
        if (!svc->acls[i].active && free_idx < 0) {
            free_idx = (int32_t)i;
        }
    }
    if (free_idx < 0) {
        return BH_PWR_ERR_QUEUE_FULL;
    }
    svc->acls[free_idx].pid = pid;
    svc->acls[free_idx].cap_mask = cap_mask;
    svc->acls[free_idx].process_object_id = process_object_id;
    svc->acls[free_idx].boot_session_id = boot_session_id;
    svc->acls[free_idx].active = 1U;
    svc->acl_count++;
    return BH_PWR_OK;
}

bh_pwr_status_t bh_dev_pwr_acl_grant(bh_dev_pwr_service_t *svc, uint32_t pid, uint32_t cap_mask) {
    return bh_dev_pwr_acl_grant_identity(svc, pid, 0ULL, 0ULL, cap_mask);
}

void bh_dev_pwr_acl_revoke(bh_dev_pwr_service_t *svc, uint32_t pid) {
    if (!svc || pid == 0U) {
        return;
    }
    for (uint32_t i = 0U; i < BH_DEV_PWR_MAX_ACLS; ++i) {
        if (svc->acls[i].active && svc->acls[i].pid == pid) {
            memset(&svc->acls[i], 0, sizeof(svc->acls[i]));
            if (svc->acl_count > 0U) {
                svc->acl_count--;
            }
            return;
        }
    }
}

uint32_t bh_dev_pwr_acl_lookup(const bh_dev_pwr_service_t *svc, uint32_t pid) {
    if (!svc || pid == 0U) {
        return 0U;
    }
    for (uint32_t i = 0U; i < BH_DEV_PWR_MAX_ACLS; ++i) {
        if (svc->acls[i].active && svc->acls[i].pid == pid) {
            return svc->acls[i].cap_mask;
        }
    }
    return 0U;
}

uint32_t bh_dev_pwr_acl_lookup_identity(bh_dev_pwr_service_t *svc,
                                        uint32_t pid,
                                        uint64_t process_object_id,
                                        uint64_t boot_session_id) {
    if (!svc || pid == 0U) {
        return 0U;
    }
    for (uint32_t i = 0U; i < BH_DEV_PWR_MAX_ACLS; ++i) {
        if (svc->acls[i].active && svc->acls[i].pid == pid) {
            /* Evict stale grant on PID reuse or boot session mismatch */
            if (svc->acls[i].process_object_id != 0ULL && process_object_id != 0ULL &&
                svc->acls[i].process_object_id != process_object_id) {
                bh_dev_pwr_acl_revoke(svc, pid);
                return 0U;
            }
            if (svc->acls[i].boot_session_id != 0ULL && boot_session_id != 0ULL &&
                svc->acls[i].boot_session_id != boot_session_id) {
                bh_dev_pwr_acl_revoke(svc, pid);
                return 0U;
            }
            return svc->acls[i].cap_mask;
        }
    }
    return 0U;
}

bh_pwr_status_t bh_dev_pwr_service_tick(bh_dev_pwr_service_t *svc, uint64_t now_ns) {
    if (!svc || !svc->backend || !svc->backend->ops) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    svc->last_now_ns = now_ns;

    /* Drain backend events into service event queue in deterministic order */
    bh_power_event_v1_t bev;
    while (svc->backend->ops->get_event &&
           svc->backend->ops->get_event(svc->backend->ctx, &bev) == BH_PWR_OK) {
        bh_power_event_queue_push(&svc->events, (bh_power_event_type_t)bev.type,
                                  bev.data_source, bev.severity, bev.arg0, bev.arg1, bev.timestamp_ns);
    }

    bh_battery_info_v1_t bat;
    bh_pwr_status_t bat_st = bh_battery_monitor_poll(&svc->battery_mon, svc->backend, &svc->events, now_ns, &bat);

    bh_thermal_info_v1_t therm;
    bh_pwr_status_t therm_st = bh_thermal_policy_svc_evaluate(&svc->thermal_svc, svc->backend, &svc->events, now_ns, &therm);
    if (therm_st == BH_PWR_OK) {
        bh_charging_policy_set_thermal_cap(&svc->charging_pol, svc->backend, therm.charger_cap_pct);
    }

    bh_charger_info_v1_t chg;
    (void)bh_charging_policy_poll(&svc->charging_pol, svc->backend, &svc->events, now_ns, &chg);

    uint8_t ext_pwr = (bat_st == BH_PWR_OK) ? bat.external_power : 0U;
    uint8_t therm_hot = (therm_st == BH_PWR_OK && therm.overall_severity >= BH_THERMAL_SEV_HOT) ? 1U : 0U;
    uint8_t crit = (bat_st == BH_PWR_OK && svc->battery_mon.critical_active) ||
                   (therm_st == BH_PWR_OK && therm.overall_severity >= BH_THERMAL_SEV_CRITICAL);
    uint8_t src = (bat_st == BH_PWR_OK) ? bat.data_source : (uint8_t)BH_PWR_SRC_NONE;

    bh_power_state_apply_conditions(&svc->state_sm, ext_pwr, therm_hot, crit, &svc->events, src, now_ns);
    return BH_PWR_OK;
}

bh_pwr_status_t bh_dev_pwr_ipc_dispatch_ex(bh_dev_pwr_service_t *svc,
                                           uint32_t kernel_sender_pid,
                                           uint64_t process_object_id,
                                           uint64_t boot_session_id,
                                           const bh_pwr_msg_header_t *req_hdr,
                                           const void *req_payload,
                                           uint32_t req_len,
                                           bh_pwr_msg_header_t *resp_hdr,
                                           void *resp_payload,
                                           uint32_t resp_cap,
                                           uint32_t *resp_len) {
    if (!svc || !svc->backend || !svc->backend->ops || !req_hdr || !resp_hdr || !resp_len) {
        return BH_PWR_ERR_INVALID_ARG;
    }

    memset(resp_hdr, 0, sizeof(*resp_hdr));
    resp_hdr->abi_version = BH_POWER_ABI_VERSION;
    resp_hdr->opcode = req_hdr->opcode;
    resp_hdr->seq = req_hdr->seq;
    *resp_len = 0U;

    if (req_hdr->abi_version != BH_POWER_ABI_VERSION || req_hdr->payload_len != req_len) {
        resp_hdr->status = BH_PWR_ERR_MALFORMED;
        return BH_PWR_ERR_MALFORMED;
    }

    uint32_t caller_caps = bh_dev_pwr_acl_lookup_identity(
        svc, kernel_sender_pid, process_object_id, boot_session_id);
    uint32_t req_cap = required_cap_for_op((bh_pwr_opcode_t)req_hdr->opcode);
    if (req_cap == 0xFFFFFFFFU) {
        resp_hdr->status = BH_PWR_ERR_UNSUPPORTED;
        return BH_PWR_ERR_UNSUPPORTED;
    }
    if ((caller_caps & req_cap) != req_cap) {
        resp_hdr->status = BH_PWR_ERR_UNAUTHORIZED;
        return BH_PWR_ERR_UNAUTHORIZED;
    }

    bh_pwr_status_t st = BH_PWR_OK;
    switch ((bh_pwr_opcode_t)req_hdr->opcode) {
        case BH_PWR_OP_GET_CAPABILITIES: {
            if (resp_cap < sizeof(bh_power_capabilities_v1_t) || !resp_payload) {
                st = BH_PWR_ERR_INVALID_ARG;
                break;
            }
            if (!svc->backend->ops->get_capabilities) {
                st = BH_PWR_ERR_UNSUPPORTED;
                break;
            }
            bh_power_capabilities_v1_t caps;
            st = svc->backend->ops->get_capabilities(svc->backend->ctx, &caps);
            if (st == BH_PWR_OK) {
                memcpy(resp_payload, &caps, sizeof(caps));
                *resp_len = sizeof(caps);
            }
            break;
        }
        case BH_PWR_OP_GET_BATTERY_INFO: {
            if (resp_cap < sizeof(bh_battery_info_v1_t) || !resp_payload) {
                st = BH_PWR_ERR_INVALID_ARG;
                break;
            }
            bh_battery_info_v1_t bat;
            st = bh_battery_monitor_poll(&svc->battery_mon, svc->backend, &svc->events, svc->last_now_ns, &bat);
            if (st == BH_PWR_OK) {
                memcpy(resp_payload, &bat, sizeof(bat));
                *resp_len = sizeof(bat);
            }
            break;
        }
        case BH_PWR_OP_GET_CHARGER_INFO: {
            if (resp_cap < sizeof(bh_charger_info_v1_t) || !resp_payload) {
                st = BH_PWR_ERR_INVALID_ARG;
                break;
            }
            bh_charger_info_v1_t chg;
            st = bh_charging_policy_poll(&svc->charging_pol, svc->backend, &svc->events, svc->last_now_ns, &chg);
            if (st == BH_PWR_OK) {
                memcpy(resp_payload, &chg, sizeof(chg));
                *resp_len = sizeof(chg);
            }
            break;
        }
        case BH_PWR_OP_SET_CHARGING_POLICY: {
            if (req_len != sizeof(bh_charging_policy_req_v1_t) || !req_payload) {
                st = BH_PWR_ERR_MALFORMED;
                break;
            }
            bh_charging_policy_req_v1_t req;
            memcpy(&req, req_payload, sizeof(req));
            st = bh_charging_policy_apply(&svc->charging_pol, svc->backend, &req);
            break;
        }
        case BH_PWR_OP_GET_THERMAL_INFO: {
            if (resp_cap < sizeof(bh_thermal_info_v1_t) || !resp_payload) {
                st = BH_PWR_ERR_INVALID_ARG;
                break;
            }
            bh_thermal_info_v1_t therm;
            st = bh_thermal_policy_svc_evaluate(&svc->thermal_svc, svc->backend, &svc->events, svc->last_now_ns, &therm);
            if (st == BH_PWR_OK) {
                memcpy(resp_payload, &therm, sizeof(therm));
                *resp_len = sizeof(therm);
            }
            break;
        }
        case BH_PWR_OP_GET_POWER_STATUS: {
            if (resp_cap < sizeof(bh_power_status_v1_t) || !resp_payload) {
                st = BH_PWR_ERR_INVALID_ARG;
                break;
            }
            bh_power_status_v1_t out;
            memset(&out, 0, sizeof(out));
            out.active_profile = (uint8_t)svc->state_sm.active_profile;
            out.requested_profile = (uint8_t)svc->state_sm.requested_profile;
            out.lifecycle_state = (uint8_t)svc->state_sm.lifecycle_state;
            out.data_source = svc->battery_mon.has_sample ? svc->battery_mon.last_info.data_source : (uint8_t)BH_PWR_SRC_NONE;
            out.thermal_severity = svc->thermal_svc.last_info.overall_severity;
            out.low_battery_active = svc->battery_mon.low_active;
            out.critical_battery_active = svc->battery_mon.critical_active;
            out.shutdown_recommended = svc->state_sm.shutdown_recommended;
            out.active_wake_locks = bh_power_state_wake_lock_count(&svc->state_sm);
            out.last_wake_source = (uint32_t)svc->state_sm.last_wake_source;
            out.suspend_reject_count = svc->state_sm.suspend_reject_count;
            out.backend_failure_count = svc->state_sm.backend_failure_count;
            out.timestamp_ns = svc->last_now_ns;
            memcpy(resp_payload, &out, sizeof(out));
            *resp_len = sizeof(out);
            break;
        }
        case BH_PWR_OP_SET_POWER_PROFILE: {
            if (req_len != sizeof(bh_power_profile_req_v1_t) || !req_payload) {
                st = BH_PWR_ERR_MALFORMED;
                break;
            }
            bh_power_profile_req_v1_t req;
            memcpy(&req, req_payload, sizeof(req));
            st = bh_power_state_set_profile(&svc->state_sm, (bh_power_profile_t)req.profile,
                                            &svc->events, BH_PWR_SRC_SIMULATED, svc->last_now_ns);
            break;
        }
        case BH_PWR_OP_REQUEST_SUSPEND: {
            if (req_len != sizeof(bh_suspend_req_v1_t) || !req_payload) {
                st = BH_PWR_ERR_MALFORMED;
                break;
            }
            bh_suspend_req_v1_t req;
            memcpy(&req, req_payload, sizeof(req));
            st = bh_power_state_request_lifecycle(&svc->state_sm, svc->backend,
                                                  (bh_device_lifecycle_state_t)req.target_state,
                                                  &svc->events, BH_PWR_SRC_SIMULATED, svc->last_now_ns);
            break;
        }
        case BH_PWR_OP_SIGNAL_WAKE: {
            if (req_len != sizeof(bh_suspend_req_v1_t) || !req_payload) {
                st = BH_PWR_ERR_MALFORMED;
                break;
            }
            bh_suspend_req_v1_t req;
            memcpy(&req, req_payload, sizeof(req));
            st = bh_power_state_signal_wake(&svc->state_sm, svc->backend,
                                            (bh_wake_source_t)req.wake_source,
                                            &svc->events, BH_PWR_SRC_SIMULATED, svc->last_now_ns);
            break;
        }
        case BH_PWR_OP_ACQUIRE_WAKE_LOCK: {
            if (req_len != sizeof(bh_suspend_req_v1_t) || !req_payload) {
                st = BH_PWR_ERR_MALFORMED;
                break;
            }
            bh_suspend_req_v1_t req;
            memcpy(&req, req_payload, sizeof(req));
            st = bh_power_state_acquire_wake_lock(&svc->state_sm, req.wake_lock_id);
            break;
        }
        case BH_PWR_OP_RELEASE_WAKE_LOCK: {
            if (req_len != sizeof(bh_suspend_req_v1_t) || !req_payload) {
                st = BH_PWR_ERR_MALFORMED;
                break;
            }
            bh_suspend_req_v1_t req;
            memcpy(&req, req_payload, sizeof(req));
            st = bh_power_state_release_wake_lock(&svc->state_sm, req.wake_lock_id);
            break;
        }
        case BH_PWR_OP_POLL_EVENT: {
            if (resp_cap < sizeof(bh_power_event_v1_t) || !resp_payload) {
                st = BH_PWR_ERR_INVALID_ARG;
                break;
            }
            bh_power_event_v1_t ev;
            st = bh_power_event_queue_pop(&svc->events, &ev);
            if (st == BH_PWR_OK) {
                memcpy(resp_payload, &ev, sizeof(ev));
                *resp_len = sizeof(ev);
            }
            break;
        }
        case BH_PWR_OP_GET_THERMAL_SUMMARY: {
            if (resp_cap < sizeof(bh_thermal_summary_v1_t) || !resp_payload) {
                st = BH_PWR_ERR_INVALID_ARG;
                break;
            }
            bh_thermal_info_v1_t therm;
            st = bh_thermal_policy_svc_evaluate(&svc->thermal_svc, svc->backend, &svc->events, svc->last_now_ns, &therm);
            if (st == BH_PWR_OK) {
                bh_thermal_summary_v1_t sum = {
                    .overall_severity = therm.overall_severity,
                    .zone_count = therm.zone_count,
                    .data_source = therm.data_source,
                    .reserved = 0U,
                    .active_mitigations = therm.active_mitigations,
                    .max_freq_pct = therm.max_freq_pct,
                    .charger_cap_pct = therm.charger_cap_pct,
                    .timestamp_ns = therm.timestamp_ns,
                };
                memcpy(resp_payload, &sum, sizeof(sum));
                *resp_len = sizeof(sum);
            }
            break;
        }
        case BH_PWR_OP_GET_THERMAL_ZONE: {
            if (req_len != sizeof(bh_thermal_zone_req_v1_t) || !req_payload ||
                resp_cap < sizeof(bh_thermal_zone_reading_v1_t) || !resp_payload) {
                st = BH_PWR_ERR_MALFORMED;
                break;
            }
            bh_thermal_zone_req_v1_t zreq;
            memcpy(&zreq, req_payload, sizeof(zreq));
            if (zreq.zone_id >= BH_THERMAL_MAX_ZONES) {
                st = BH_PWR_ERR_INVALID_ARG;
                break;
            }
            bh_thermal_zone_reading_v1_t r = svc->thermal_svc.last_info.zones[zreq.zone_id];
            memcpy(resp_payload, &r, sizeof(r));
            *resp_len = sizeof(r);
            st = BH_PWR_OK;
            break;
        }
        default:
            st = BH_PWR_ERR_UNSUPPORTED;
            break;
    }

    resp_hdr->payload_len = *resp_len;
    resp_hdr->status = st;
    return st;
}

bh_pwr_status_t bh_dev_pwr_ipc_dispatch(bh_dev_pwr_service_t *svc,
                                        uint32_t kernel_sender_pid,
                                        const bh_pwr_msg_header_t *req_hdr,
                                        const void *req_payload,
                                        uint32_t req_len,
                                        bh_pwr_msg_header_t *resp_hdr,
                                        void *resp_payload,
                                        uint32_t resp_cap,
                                        uint32_t *resp_len) {
    return bh_dev_pwr_ipc_dispatch_ex(svc, kernel_sender_pid, 0ULL, 0ULL,
                                      req_hdr, req_payload, req_len,
                                      resp_hdr, resp_payload, resp_cap, resp_len);
}
