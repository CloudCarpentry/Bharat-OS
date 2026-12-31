# IPC Authorization and Capability Evidence Report

Tool: `BH-CAP-P0-004A`
Source revision: `eabdc42aab896579f1a8a4878b20355274d742a3`

This report is static evidence. It does not claim complete security verification. No operation is marked verified secure. Manual review is required unless an accepted documented policy exemption is found.

## Summary

| Measure | Value |
|---|---:|
| Services | 15 |
| Operations | 159 |
| Registered operations | 141 |
| Contract-only operations | 18 |
| Manual review required | 159 |
| Documented public operations | 0 |
| Unresolved opcodes | 14 |
| Missing handlers | 38 |
| Duplicate opcodes | 0 |
| Unresolved dispatch paths | 15 |
| Findings | 65 |

Authorization status counts: `EVIDENCE_FOUND`=25, `REVIEW_REQUIRED`=73, `UNKNOWN`=61

## Services

| Service | Dispatchers | Operations | Contract status | Production resolver |
|---|---|---:|---|---|
| `device.accelmgr` | `bh_service_handle_msg` | 17 | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` |
| `device.inputmgr` | `bh_input_service_serve` | 4 | `BLOCKED` | `EVIDENCE_FOUND` |
| `device_power` | `service_loop`, `bh_dev_pwr_ipc_dispatch_ex` | 17 | `BLOCKED` | `EVIDENCE_FOUND` |
| `devmgr` | `devmgr_handle_message` | 10 | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` |
| `mobile` | `service_loop`, `bh_tel_ipc_dispatch`, `handle_sms_chunk`, `bh_tel_server_handle_request_id` | 20 | `BLOCKED` | `EVIDENCE_FOUND` |
| `namesvc` | `namesvc_ipc_handle_request` | 4 | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` |
| `netmgr` | — | 0 | `UNKNOWN` | `EVIDENCE_FOUND` |
| `netstack` | `netstack_ipc_handle` | 8 | `BLOCKED` | `EVIDENCE_FOUND` |
| `process_manager` | `process_manager_loop` | 10 | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` |
| `security.crypto` | `crypto_dispatch_request` | 15 | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` |
| `servicemgr` | `servicemgr_poll_once` | 8 | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` |
| `system.display_broker` | `serve_desktop`, `serve_window`, `bh_broker_serve` | 27 | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` |
| `system.filesystem` | `fs_service_handle_req` | 5 | `BLOCKED` | `EVIDENCE_FOUND` |
| `telemetrymgr` | `bh_service_handle_msg` | 7 | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` |
| `vm_manager` | `request_size`, `serve_request`, `bh_vm_manager_poll_once` | 7 | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` |

## Operations

| Service | Namespace | Opcode | Operation | Handler | Registration | Authorization | Review | Source |
|---|---|---:|---|---|---|---|---|---|
| `device.accelmgr` | `device.accelmgr/unresolved` | 1 | `NUMERIC_OPCODE_1` | — | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:64` |
| `device.accelmgr` | `device.accelmgr/unresolved` | 2 | `NUMERIC_OPCODE_2` | — | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:69` |
| `device.accelmgr` | `device.accelmgr/unresolved` | 3 | `NUMERIC_OPCODE_3` | — | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:74` |
| `device.accelmgr` | `device.accelmgr/unresolved` | 4 | `NUMERIC_OPCODE_4` | — | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:79` |
| `device.accelmgr` | `device.accelmgr/unresolved` | 5 | `NUMERIC_OPCODE_5` | — | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:84` |
| `device.accelmgr` | `device.accelmgr/unresolved` | 6 | `NUMERIC_OPCODE_6` | — | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:89` |
| `device.accelmgr` | `device.accelmgr/unresolved` | 7 | `NUMERIC_OPCODE_7` | — | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:94` |
| `device.accelmgr` | `device.accelmgr/unresolved` | 8 | `NUMERIC_OPCODE_8` | — | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:99` |
| `device.accelmgr` | `device.accelmgr/unresolved` | 9 | `NUMERIC_OPCODE_9` | — | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:104` |
| `device.accelmgr` | `device.accelmgr/unresolved` | 10 | `NUMERIC_OPCODE_10` | — | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:109` |
| `device.accelmgr` | `device.accelmgr/unresolved` | 11 | `NUMERIC_OPCODE_11` | — | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:114` |
| `device.accelmgr` | `device.accelmgr/unresolved` | 12 | `NUMERIC_OPCODE_12` | — | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:119` |
| `device.accelmgr` | `device.accelmgr/unresolved` | 13 | `NUMERIC_OPCODE_13` | — | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:124` |
| `device.accelmgr` | `device.accelmgr/unresolved` | 14 | `NUMERIC_OPCODE_14` | — | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:129` |
| `device.accelmgr` | `device.accelmgr/unresolved` | 15 | `NUMERIC_OPCODE_15` | — | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:134` |
| `device.accelmgr` | `device.accelmgr/unresolved` | 16 | `NUMERIC_OPCODE_16` | — | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:139` |
| `device.accelmgr` | `device.accelmgr/unresolved` | 17 | `NUMERIC_OPCODE_17` | — | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:144` |
| `device.inputmgr` | `device.inputmgr/unresolved` | UNRESOLVED | `BH_INPUT_SERVICE_OP_DRAIN` | `drain` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/device/inputmgr/service.c:258` |
| `device.inputmgr` | `device.inputmgr/unresolved` | UNRESOLVED | `BH_INPUT_SERVICE_OP_NOTIFY_READER` | `notify_reader` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `core/services/device/inputmgr/service.c:264` |
| `device.inputmgr` | `device.inputmgr/unresolved` | UNRESOLVED | `BH_INPUT_SERVICE_OP_PROVIDE_DEVICE` | `provide_device` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `core/services/device/inputmgr/service.c:268` |
| `device.inputmgr` | `device.inputmgr/unresolved` | UNRESOLVED | `BH_INPUT_SERVICE_OP_PROVIDE_QUEUE` | `provide_queue` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `core/services/device/inputmgr/service.c:273` |
| `device_power` | `device_power/bharat_battery_v1` | 1 | `BH_PWR_OP_GET_CAPABILITIES` | `get_capabilities` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/device_power/power_backend_adapter.c:213` |
| `device_power` | `device_power/bharat_battery_v1` | 2 | `BH_PWR_OP_GET_BATTERY_INFO` | `bh_battery_monitor_poll` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/device_power/power_backend_adapter.c:230` |
| `device_power` | `device_power/bharat_battery_v1` | 3 | `BH_PWR_OP_GET_CHARGER_INFO` | `bh_charging_policy_poll` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/device_power/power_backend_adapter.c:243` |
| `device_power` | `device_power/bharat_battery_v1` | 4 | `BH_PWR_OP_SET_CHARGING_POLICY` | `memcpy` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/device_power/power_backend_adapter.c:256` |
| `device_power` | `device_power/bharat_battery_v1` | 5 | `BH_PWR_OP_GET_THERMAL_INFO` | `bh_thermal_policy_svc_evaluate` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/device_power/power_backend_adapter.c:266` |
| `device_power` | `device_power/bharat_battery_v1` | 6 | `BH_PWR_OP_GET_POWER_STATUS` | `bh_power_state_wake_lock_count` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/device_power/power_backend_adapter.c:279` |
| `device_power` | `device_power/bharat_battery_v1` | 7 | `BH_PWR_OP_SET_POWER_PROFILE` | `memcpy` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/device_power/power_backend_adapter.c:303` |
| `device_power` | `device_power/bharat_battery_v1` | 8 | `BH_PWR_OP_REQUEST_SUSPEND` | `memcpy` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/device_power/power_backend_adapter.c:314` |
| `device_power` | `device_power/bharat_battery_v1` | 9 | `BH_PWR_OP_SIGNAL_WAKE` | `bh_power_state_signal_wake` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/device_power/power_backend_adapter.c:326` |
| `device_power` | `device_power/bharat_battery_v1` | 10 | `BH_PWR_OP_ACQUIRE_WAKE_LOCK` | `bh_power_state_acquire_wake_lock` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/device_power/power_backend_adapter.c:338` |
| `device_power` | `device_power/bharat_battery_v1` | 11 | `BH_PWR_OP_RELEASE_WAKE_LOCK` | `bh_power_state_release_wake_lock` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/device_power/power_backend_adapter.c:348` |
| `device_power` | `device_power/bharat_battery_v1` | 12 | `BH_PWR_OP_POLL_EVENT` | `bh_power_event_queue_pop` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/device_power/power_backend_adapter.c:358` |
| `device_power` | `device_power/bharat_battery_v1` | 13 | `BH_PWR_OP_SIM_INJECT` | — | `CONTRACT_DECLARED_NOT_DISPATCHED` | `UNKNOWN` | `REVIEW_REQUIRED` | `interface/contracts/power/bharat_battery_v1.h:87` |
| `device_power` | `device_power/bharat_battery_v1` | 14 | `BH_PWR_OP_GET_THERMAL_SUMMARY` | `bh_thermal_policy_svc_evaluate` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/device_power/power_backend_adapter.c:371` |
| `device_power` | `device_power/bharat_battery_v1` | 15 | `BH_PWR_OP_GET_THERMAL_ZONE` | `memcpy` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/device_power/power_backend_adapter.c:394` |
| `device_power` | `device_power/bharat_battery_v1` | 16 | `BH_PWR_OP_GRANT_CLIENT` | `memcpy` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `core/services/device_power/main.c:109` |
| `device_power` | `device_power/bharat_battery_v1` | 17 | `BH_PWR_OP_REVOKE_CLIENT` | `memcpy` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `core/services/device_power/main.c:109` |
| `devmgr` | `devmgr/contract` | 1 | `DEVMGR_OP_HOTPLUG_DEVICE` | `handle_hotplug` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/devmgr/devmgr_core.c:1114` |
| `devmgr` | `devmgr/contract` | 2 | `DEVMGR_OP_BIND_DRIVER` | `handle_bind` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/devmgr/devmgr_core.c:1120` |
| `devmgr` | `devmgr/contract` | 3 | `DEVMGR_OP_REMOVE_DEVICE` | `handle_remove` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/devmgr/devmgr_core.c:1132` |
| `devmgr` | `devmgr/contract` | 4 | `DEVMGR_OP_RESET_DEVICE` | `handle_reset` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/devmgr/devmgr_core.c:1138` |
| `devmgr` | `devmgr/contract` | 5 | `DEVMGR_OP_QUERY_DEVICE` | `handle_query` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/devmgr/devmgr_core.c:1144` |
| `devmgr` | `devmgr/contract` | 6 | `DEVMGR_OP_UNBIND_DRIVER` | `handle_unbind` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/devmgr/devmgr_core.c:1126` |
| `devmgr` | `devmgr/contract` | 7 | `DEVMGR_OP_SUSPEND_DEVICE` | `handle_suspend` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/devmgr/devmgr_core.c:1150` |
| `devmgr` | `devmgr/contract` | 8 | `DEVMGR_OP_RESUME_DEVICE` | `handle_resume` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/devmgr/devmgr_core.c:1156` |
| `devmgr` | `devmgr/contract` | 9 | `DEVMGR_OP_REPORT_FAULT` | `handle_report_fault` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/devmgr/devmgr_core.c:1162` |
| `devmgr` | `devmgr/contract` | 10 | `DEVMGR_OP_RECOVER_DEVICE` | `handle_recover` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/devmgr/devmgr_core.c:1168` |
| `mobile` | `mobile/bharat_telephony_v1` | 1 | `BH_TEL_OP_GET_MODEM_INFO` | `get_info` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/mobile/sim_cellular_service.c:617` |
| `mobile` | `mobile/bharat_telephony_v1` | 2 | `BH_TEL_OP_GET_SIM_STATUS` | `get_sim` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/mobile/sim_cellular_service.c:623` |
| `mobile` | `mobile/bharat_telephony_v1` | 3 | `BH_TEL_OP_UNLOCK_SIM` | `unlock_sim` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/mobile/sim_cellular_service.c:629` |
| `mobile` | `mobile/bharat_telephony_v1` | 4 | `BH_TEL_OP_GET_REG_STATUS` | `get_reg` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/mobile/sim_cellular_service.c:639` |
| `mobile` | `mobile/bharat_telephony_v1` | 5 | `BH_TEL_OP_GET_SIGNAL` | `get_signal` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/mobile/sim_cellular_service.c:645` |
| `mobile` | `mobile/bharat_telephony_v1` | 6 | `BH_TEL_OP_SET_AIRPLANE_MODE` | `set_airplane` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/mobile/sim_cellular_service.c:651` |
| `mobile` | `mobile/bharat_telephony_v1` | 7 | `BH_TEL_OP_DIAL_CALL` | `memcpy` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/mobile/sim_cellular_service.c:658` |
| `mobile` | `mobile/bharat_telephony_v1` | 8 | `BH_TEL_OP_ANSWER_CALL` | `answer` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/mobile/sim_cellular_service.c:669` |
| `mobile` | `mobile/bharat_telephony_v1` | 9 | `BH_TEL_OP_HANGUP_CALL` | `hangup` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/mobile/sim_cellular_service.c:675` |
| `mobile` | `mobile/bharat_telephony_v1` | 10 | `BH_TEL_OP_GET_CALL_STATE` | `get_call` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/mobile/sim_cellular_service.c:681` |
| `mobile` | `mobile/bharat_telephony_v1` | 11 | `BH_TEL_OP_SEND_SMS` | `send_sms` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/mobile/sim_cellular_service.c:687` |
| `mobile` | `mobile/bharat_telephony_v1` | 12 | `BH_TEL_OP_RECV_SMS` | `pop_sms` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/mobile/sim_cellular_service.c:700` |
| `mobile` | `mobile/bharat_telephony_v1` | 13 | `BH_TEL_OP_CONNECT_DATA` | `connect_data` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/mobile/sim_cellular_service.c:706` |
| `mobile` | `mobile/bharat_telephony_v1` | 14 | `BH_TEL_OP_DISCONNECT_DATA` | `disconnect_data` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/mobile/sim_cellular_service.c:717` |
| `mobile` | `mobile/bharat_telephony_v1` | 15 | `BH_TEL_OP_GET_DATA_SESSION` | `get_data` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/mobile/sim_cellular_service.c:723` |
| `mobile` | `mobile/bharat_telephony_v1` | 16 | `BH_TEL_OP_RESTART_MODEM` | `restart` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/mobile/sim_cellular_service.c:729` |
| `mobile` | `mobile/bharat_telephony_v1` | 17 | `BH_TEL_OP_SEND_SMS_CHUNK` | `handle_sms_chunk` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/mobile/telephony_service_ipc.c:343` |
| `mobile` | `mobile/bharat_telephony_v1` | 18 | `BH_TEL_OP_RECV_SMS_CHUNK` | `handle_sms_chunk` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/mobile/telephony_service_ipc.c:343` |
| `mobile` | `mobile/bharat_telephony_v1` | 19 | `BH_TEL_OP_GRANT_CLIENT` | `bh_tel_server_grant_client_identity` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `core/services/mobile/main.c:102` |
| `mobile` | `mobile/bharat_telephony_v1` | 20 | `BH_TEL_OP_REVOKE_CLIENT` | `bh_tel_server_revoke_client` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `core/services/mobile/main.c:102` |
| `namesvc` | `namesvc/contract` | 1 | `BHARAT_NAMESVC_OP_REGISTER` | `namesvc_registry_add` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/namesvc/src/ipc_dispatch.c:35` |
| `namesvc` | `namesvc/contract` | 2 | `BHARAT_NAMESVC_OP_LOOKUP` | `namesvc_registry_lookup` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/namesvc/src/ipc_dispatch.c:15` |
| `namesvc` | `namesvc/contract` | 3 | `BHARAT_NAMESVC_OP_UNREGISTER` | `namesvc_registry_remove` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/namesvc/src/ipc_dispatch.c:55` |
| `namesvc` | `namesvc/contract` | 4 | `BHARAT_NAMESVC_OP_LIST_INTERFACES` | — | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/namesvc/src/ipc_dispatch.c:71` |
| `netstack` | `netstack/netstack_ipc` | 1 | `NETSTACK_OP_SOCKET_CREATE` | `socket_create` | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/netstack/src/netstack_ipc.c:108` |
| `netstack` | `netstack/netstack_ipc` | 2 | `NETSTACK_OP_SOCKET_BIND` | `socket_bind` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `core/services/netstack/src/netstack_ipc.c:135` |
| `netstack` | `netstack/netstack_ipc` | 3 | `NETSTACK_OP_SOCKET_LISTEN` | `tcp_listen_backlog` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `core/services/netstack/src/netstack_ipc.c:160` |
| `netstack` | `netstack/netstack_ipc` | 4 | `NETSTACK_OP_SOCKET_ACCEPT` | `tcp_accept` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `core/services/netstack/src/netstack_ipc.c:181` |
| `netstack` | `netstack/netstack_ipc` | 5 | `NETSTACK_OP_SOCKET_CONNECT` | `tcp_connect` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `core/services/netstack/src/netstack_ipc.c:214` |
| `netstack` | `netstack/netstack_ipc` | 6 | `NETSTACK_OP_SOCKET_SEND` | `udp_tx` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `core/services/netstack/src/netstack_ipc.c:234` |
| `netstack` | `netstack/netstack_ipc` | 7 | `NETSTACK_OP_SOCKET_RECV` | — | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `core/services/netstack/src/netstack_ipc.c:256` |
| `netstack` | `netstack/netstack_ipc` | 8 | `NETSTACK_OP_SOCKET_CLOSE` | `socket_close` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `core/services/netstack/src/netstack_ipc.c:284` |
| `process_manager` | `process_manager/contract` | 1 | `PM_OP_CREATE` | `process_manager_handle_create` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/process_manager/process_manager.c:950` |
| `process_manager` | `process_manager/contract` | 2 | `PM_OP_START` | `process_manager_handle_start` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/process_manager/process_manager.c:968` |
| `process_manager` | `process_manager/contract` | 3 | `PM_OP_STOP` | `process_manager_handle_stop` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/process_manager/process_manager.c:986` |
| `process_manager` | `process_manager/contract` | 4 | `PM_OP_QUERY` | `process_manager_handle_query` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/process_manager/process_manager.c:1004` |
| `process_manager` | `process_manager/contract_v1` | 16 | `BH_PM_OP_SPAWN_V1` | `bh_pm_handle_spawn_with_cap_v1` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `core/services/process_manager/process_manager.c:873` |
| `process_manager` | `process_manager/contract_v1` | 17 | `BH_PM_OP_QUERY_V1` | `bh_pm_handle_query_v1` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/process_manager/process_manager.c:887` |
| `process_manager` | `process_manager/contract_v1` | 18 | `BH_PM_OP_REQUEST_TERMINATE_V1` | `bh_pm_handle_terminate_v1` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/process_manager/process_manager.c:898` |
| `process_manager` | `process_manager/contract_v1` | 19 | `BH_PM_OP_WAIT_V1` | `bh_pm_handle_wait_v1` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/process_manager/process_manager.c:909` |
| `process_manager` | `process_manager/contract_v1` | 20 | `BH_PM_OP_REAP_V1` | `bh_pm_handle_reap_v1` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/process_manager/process_manager.c:920` |
| `process_manager` | `process_manager/contract_v1` | 21 | `BH_PM_OP_REGISTER_EXECUTABLE_V1` | `bh_pm_handle_register_executable_v1` | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/process_manager/process_manager.c:931` |
| `security.crypto` | `security.crypto/contract` | 0 | `CRYPTO_OP_GET_RANDOM` | `handle_get_random` | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/security/crypto/dispatch.c:9` |
| `security.crypto` | `security.crypto/contract` | 1 | `CRYPTO_OP_HASH_BUFFER` | — | `CONTRACT_DECLARED_NOT_DISPATCHED` | `UNKNOWN` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/crypto/contract.h:14` |
| `security.crypto` | `security.crypto/contract` | 2 | `CRYPTO_OP_SEAL` | — | `CONTRACT_DECLARED_NOT_DISPATCHED` | `UNKNOWN` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/crypto/contract.h:15` |
| `security.crypto` | `security.crypto/contract` | 3 | `CRYPTO_OP_UNSEAL` | — | `CONTRACT_DECLARED_NOT_DISPATCHED` | `UNKNOWN` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/crypto/contract.h:16` |
| `security.crypto` | `security.crypto/contract` | 4 | `CRYPTO_OP_ZEROIZE_KEY` | — | `CONTRACT_DECLARED_NOT_DISPATCHED` | `UNKNOWN` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/crypto/contract.h:17` |
| `security.crypto` | `security.crypto/unresolved` | UNRESOLVED | `CRYPTO_OP_AEAD_OPEN` | `handle_aead_open` | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/security/crypto/dispatch.c:19` |
| `security.crypto` | `security.crypto/unresolved` | UNRESOLVED | `CRYPTO_OP_AEAD_SEAL` | `handle_aead_seal` | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/security/crypto/dispatch.c:17` |
| `security.crypto` | `security.crypto/unresolved` | UNRESOLVED | `CRYPTO_OP_ENCRYPT_DUMP` | `handle_encrypt_dump` | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/security/crypto/dispatch.c:29` |
| `security.crypto` | `security.crypto/unresolved` | UNRESOLVED | `CRYPTO_OP_HASH_FINAL` | `handle_hash_final` | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/security/crypto/dispatch.c:15` |
| `security.crypto` | `security.crypto/unresolved` | UNRESOLVED | `CRYPTO_OP_HASH_INIT` | `handle_hash_init` | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/security/crypto/dispatch.c:11` |
| `security.crypto` | `security.crypto/unresolved` | UNRESOLVED | `CRYPTO_OP_HASH_UPDATE` | `handle_hash_update` | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/security/crypto/dispatch.c:13` |
| `security.crypto` | `security.crypto/unresolved` | UNRESOLVED | `CRYPTO_OP_KEY_CREATE` | `handle_key_create` | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/security/crypto/dispatch.c:25` |
| `security.crypto` | `security.crypto/unresolved` | UNRESOLVED | `CRYPTO_OP_KEY_DESTROY` | `handle_key_destroy` | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/security/crypto/dispatch.c:27` |
| `security.crypto` | `security.crypto/unresolved` | UNRESOLVED | `CRYPTO_OP_SIGN` | `handle_sign` | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/security/crypto/dispatch.c:21` |
| `security.crypto` | `security.crypto/unresolved` | UNRESOLVED | `CRYPTO_OP_VERIFY` | `handle_verify` | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/security/crypto/dispatch.c:23` |
| `servicemgr` | `servicemgr/contract` | 1 | `SM_OP_REGISTER` | `servicemgr_handle_register` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/servicemgr/servicemgr.c:576` |
| `servicemgr` | `servicemgr/contract` | 2 | `SM_OP_START` | `servicemgr_handle_start` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/servicemgr/servicemgr.c:577` |
| `servicemgr` | `servicemgr/contract` | 3 | `SM_OP_STOP` | `servicemgr_handle_stop` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/servicemgr/servicemgr.c:578` |
| `servicemgr` | `servicemgr/contract` | 4 | `SM_OP_QUERY` | `servicemgr_handle_query` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/servicemgr/servicemgr.c:579` |
| `servicemgr` | `servicemgr/contract` | 7 | `SM_OP_HEALTH_UPDATE` | `servicemgr_handle_health_update` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `core/services/servicemgr/servicemgr.c:580` |
| `servicemgr` | `servicemgr/contract` | 10 | `SM_OP_HANDOFF_BEGIN` | `servicemgr_stage_begin` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/servicemgr/servicemgr.c:581` |
| `servicemgr` | `servicemgr/contract` | 11 | `SM_OP_HANDOFF_SERVICE` | `servicemgr_stage_service` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/servicemgr/servicemgr.c:582` |
| `servicemgr` | `servicemgr/contract` | 12 | `SM_OP_HANDOFF_COMMIT` | `servicemgr_stage_commit` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/servicemgr/servicemgr.c:583` |
| `system.display_broker` | `system.display_broker/bharat_display_broker_v2_types` | 1 | `BH_DISPLAY_BROKER_V2_OP_ENUMERATE_DISPLAYS` | — | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `core/services/system/display_broker/broker.c:448` |
| `system.display_broker` | `system.display_broker/bharat_display_broker_v2_types` | 2 | `BH_DISPLAY_BROKER_V2_OP_QUERY_DISPLAY_MODE` | `query_mode` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `core/services/system/display_broker/broker.c:453` |
| `system.display_broker` | `system.display_broker/bharat_display_broker_v2_types` | 3 | `BH_DISPLAY_BROKER_V2_OP_QUERY_PLANE_CAPABILITIES` | — | `CONTRACT_DECLARED_NOT_DISPATCHED` | `UNKNOWN` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/display/bharat_display_broker_v2_types.h:7` |
| `system.display_broker` | `system.display_broker/bharat_display_broker_v2_types` | 4 | `BH_DISPLAY_BROKER_V2_OP_REQUEST_DISPLAY_LEASE` | — | `CONTRACT_DECLARED_NOT_DISPATCHED` | `UNKNOWN` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/display/bharat_display_broker_v2_types.h:8` |
| `system.display_broker` | `system.display_broker/bharat_display_broker_v2_types` | 5 | `BH_DISPLAY_BROKER_V2_OP_ACKNOWLEDGE_LEASE_REVOCATION` | — | `CONTRACT_DECLARED_NOT_DISPATCHED` | `UNKNOWN` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/display/bharat_display_broker_v2_types.h:9` |
| `system.display_broker` | `system.display_broker/bharat_display_broker_v2_types` | 6 | `BH_DISPLAY_BROKER_V2_OP_RELEASE_DISPLAY_LEASE` | — | `CONTRACT_DECLARED_NOT_DISPATCHED` | `UNKNOWN` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/display/bharat_display_broker_v2_types.h:10` |
| `system.display_broker` | `system.display_broker/bharat_display_broker_v2_types` | 7 | `BH_DISPLAY_BROKER_V2_OP_CREATE_SURFACE` | — | `CONTRACT_DECLARED_NOT_DISPATCHED` | `UNKNOWN` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/display/bharat_display_broker_v2_types.h:11` |
| `system.display_broker` | `system.display_broker/bharat_display_broker_v2_types` | 8 | `BH_DISPLAY_BROKER_V2_OP_DESTROY_SURFACE` | — | `CONTRACT_DECLARED_NOT_DISPATCHED` | `UNKNOWN` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/display/bharat_display_broker_v2_types.h:12` |
| `system.display_broker` | `system.display_broker/bharat_display_broker_v2_types` | 9 | `BH_DISPLAY_BROKER_V2_OP_REGISTER_BUFFER` | — | `CONTRACT_DECLARED_NOT_DISPATCHED` | `UNKNOWN` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/display/bharat_display_broker_v2_types.h:13` |
| `system.display_broker` | `system.display_broker/bharat_display_broker_v2_types` | 10 | `BH_DISPLAY_BROKER_V2_OP_RELEASE_BUFFER` | — | `CONTRACT_DECLARED_NOT_DISPATCHED` | `UNKNOWN` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/display/bharat_display_broker_v2_types.h:14` |
| `system.display_broker` | `system.display_broker/bharat_display_broker_v2_types` | 11 | `BH_DISPLAY_BROKER_V2_OP_ATTACH_BUFFER` | — | `CONTRACT_DECLARED_NOT_DISPATCHED` | `UNKNOWN` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/display/bharat_display_broker_v2_types.h:15` |
| `system.display_broker` | `system.display_broker/bharat_display_broker_v2_types` | 12 | `BH_DISPLAY_BROKER_V2_OP_PRESENT_SURFACE` | — | `CONTRACT_DECLARED_NOT_DISPATCHED` | `UNKNOWN` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/display/bharat_display_broker_v2_types.h:16` |
| `system.display_broker` | `system.display_broker/bharat_display_broker_v2_types` | 13 | `BH_DISPLAY_BROKER_V2_OP_RETIRE_PRESENTATION` | — | `CONTRACT_DECLARED_NOT_DISPATCHED` | `UNKNOWN` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/display/bharat_display_broker_v2_types.h:17` |
| `system.display_broker` | `system.display_broker/bharat_display_broker_v2_types` | 14 | `BH_DISPLAY_BROKER_V2_OP_QUERY_PRESENTATION_STATUS` | — | `CONTRACT_DECLARED_NOT_DISPATCHED` | `UNKNOWN` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/display/bharat_display_broker_v2_types.h:18` |
| `system.display_broker` | `system.display_broker/bharat_display_broker_v2_types` | 15 | `BH_DISPLAY_BROKER_V2_OP_CREATE_BUFFER` | `create_buffer` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/system/display_broker/broker.c:385` |
| `system.display_broker` | `system.display_broker/bharat_display_broker_v2_types` | 16 | `BH_DISPLAY_BROKER_V2_OP_PRESENT_REGION` | `present_region` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/system/display_broker/broker.c:386` |
| `system.display_broker` | `system.display_broker/bharat_display_broker_v2_types` | 17 | `BH_DISPLAY_BROKER_V2_OP_PROVIDE_DISPLAY` | `provide_display` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `core/services/system/display_broker/broker.c:454` |
| `system.display_broker` | `system.display_broker/bharat_display_broker_v2_types` | 18 | `BH_DISPLAY_BROKER_V2_OP_CREATE_WINDOW` | `create_window` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `core/services/system/display_broker/broker.c:461` |
| `system.display_broker` | `system.display_broker/bharat_display_broker_v2_types` | 19 | `BH_DISPLAY_BROKER_V2_OP_DESTROY_WINDOW` | `remove_window` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/system/display_broker/broker.c:389` |
| `system.display_broker` | `system.display_broker/bharat_display_broker_v2_types` | 20 | `BH_DISPLAY_BROKER_V2_OP_NEXT_WINDOW_EVENTS` | `next_events` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/system/display_broker/broker.c:387` |
| `system.display_broker` | `system.display_broker/bharat_display_broker_v2_types` | 21 | `BH_DISPLAY_BROKER_V2_OP_SET_TEXT_INPUT` | `set_text_input` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/system/display_broker/broker.c:388` |
| `system.display_broker` | `system.display_broker/bharat_display_broker_v2_types` | 22 | `BH_DISPLAY_BROKER_V2_OP_QUERY_WINDOW` | `query_window` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/system/display_broker/broker.c:372` |
| `system.display_broker` | `system.display_broker/bharat_display_broker_v2_types` | 23 | `BH_DISPLAY_BROKER_V2_OP_CONTROL_WINDOW` | `control_window` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/system/display_broker/broker.c:373` |
| `system.display_broker` | `system.display_broker/bharat_display_broker_v2_types` | 24 | `BH_DISPLAY_BROKER_V2_OP_SET_DESKTOP_FRONT` | `set_desktop_front` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/system/display_broker/broker.c:374` |
| `system.display_broker` | `system.display_broker/bharat_display_broker_v2_types` | 25 | `BH_DISPLAY_BROKER_V2_OP_SET_THEME` | — | `CONTRACT_DECLARED_NOT_DISPATCHED` | `UNKNOWN` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/display/bharat_display_broker_v2_types.h:29` |
| `system.display_broker` | `system.display_broker/bharat_display_broker_v2_types` | 26 | `BH_DISPLAY_BROKER_V2_OP_PROVIDE_GPU` | `provide_gpu` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `core/services/system/display_broker/broker.c:457` |
| `system.display_broker` | `system.display_broker/bharat_display_broker_v2_types` | 27 | `BH_DISPLAY_BROKER_V2_OP_PROVIDE_GPU_MEMORY` | `provide_gpu_memory` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `core/services/system/display_broker/broker.c:458` |
| `system.filesystem` | `system.filesystem/fs_service` | 1 | `FS_IPC_OP_OPEN` | `fsd_open_file` | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/system/filesystem/main.c:95` |
| `system.filesystem` | `system.filesystem/fs_service` | 2 | `FS_IPC_OP_READ` | `fsd_read_file` | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/system/filesystem/main.c:106` |
| `system.filesystem` | `system.filesystem/fs_service` | 3 | `FS_IPC_OP_WRITE` | `fsd_write_file` | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/system/filesystem/main.c:121` |
| `system.filesystem` | `system.filesystem/fs_service` | 4 | `FS_IPC_OP_CLOSE` | `fsd_close_file` | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/system/filesystem/main.c:136` |
| `system.filesystem` | `system.filesystem/fs_service` | 5 | `FS_IPC_OP_LSEEK` | `fsd_lseek_file` | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/system/filesystem/main.c:141` |
| `telemetrymgr` | `telemetrymgr/contract` | 1 | `TELEMETRYMGR_OP_REGISTER_METRIC` | `handle_register_metric` | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/telemetrymgr/main.c:255` |
| `telemetrymgr` | `telemetrymgr/contract` | 2 | `TELEMETRYMGR_OP_UPDATE_COUNTER` | `handle_update_counter` | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/telemetrymgr/main.c:257` |
| `telemetrymgr` | `telemetrymgr/contract` | 3 | `TELEMETRYMGR_OP_UPDATE_GAUGE` | `handle_update_gauge` | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/telemetrymgr/main.c:259` |
| `telemetrymgr` | `telemetrymgr/contract` | 4 | `TELEMETRYMGR_OP_QUERY_METRIC` | `handle_query_metric` | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/telemetrymgr/main.c:261` |
| `telemetrymgr` | `telemetrymgr/contract` | 5 | `TELEMETRYMGR_OP_REQUEST_SNAPSHOT` | `handle_request_snapshot` | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/telemetrymgr/main.c:263` |
| `telemetrymgr` | `telemetrymgr/contract` | 6 | `TELEMETRYMGR_OP_RESET_METRIC` | `handle_reset_metric` | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/telemetrymgr/main.c:265` |
| `telemetrymgr` | `telemetrymgr/contract` | 7 | `TELEMETRYMGR_OP_SHUTDOWN` | `bh_service_request_shutdown` | `EVIDENCE_FOUND` | `UNKNOWN` | `REVIEW_REQUIRED` | `core/services/telemetrymgr/main.c:267` |
| `vm_manager` | `vm_manager/contract_v1` | 16 | `BH_VM_OP_CREATE_SPACE_V1` | `bh_vm_handle_create_space_v1` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `core/services/vm_manager/vm_manager.c:1015` |
| `vm_manager` | `vm_manager/contract_v1` | 17 | `BH_VM_OP_DESTROY_SPACE_V1` | `bh_vm_handle_destroy_space_v1` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/vm_manager/vm_manager.c:1024` |
| `vm_manager` | `vm_manager/contract_v1` | 18 | `BH_VM_OP_MAP_V1` | `bh_vm_handle_map_with_cap_v1` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `core/services/vm_manager/vm_manager.c:1026` |
| `vm_manager` | `vm_manager/contract_v1` | 19 | `BH_VM_OP_UNMAP_V1` | `bh_vm_handle_unmap_v1` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/vm_manager/vm_manager.c:1034` |
| `vm_manager` | `vm_manager/contract_v1` | 20 | `BH_VM_OP_PROTECT_V1` | `bh_vm_handle_protect_v1` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/vm_manager/vm_manager.c:1036` |
| `vm_manager` | `vm_manager/contract_v1` | 21 | `BH_VM_OP_QUERY_V1` | `bh_vm_handle_query_v1` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `core/services/vm_manager/vm_manager.c:961` |
| `vm_manager` | `vm_manager/contract_v1` | 22 | `BH_VM_OP_ATTACH_SPACE_V1` | `bh_vm_handle_attach_space_v1` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `REVIEW_REQUIRED` | `core/services/vm_manager/vm_manager.c:1015` |

## Unknown and Blocked Evidence

| Service | Operation | Opcode | Authorization | Contract | Ownership | Rights | Provenance |
|---|---|---:|---|---|---|---|---|
| `device.accelmgr` | `NUMERIC_OPCODE_1` | 1 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `device.accelmgr` | `NUMERIC_OPCODE_2` | 2 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `device.accelmgr` | `NUMERIC_OPCODE_3` | 3 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `device.accelmgr` | `NUMERIC_OPCODE_4` | 4 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `device.accelmgr` | `NUMERIC_OPCODE_5` | 5 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `device.accelmgr` | `NUMERIC_OPCODE_6` | 6 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `device.accelmgr` | `NUMERIC_OPCODE_7` | 7 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `device.accelmgr` | `NUMERIC_OPCODE_8` | 8 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `device.accelmgr` | `NUMERIC_OPCODE_9` | 9 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `device.accelmgr` | `NUMERIC_OPCODE_10` | 10 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `device.accelmgr` | `NUMERIC_OPCODE_11` | 11 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `device.accelmgr` | `NUMERIC_OPCODE_12` | 12 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `device.accelmgr` | `NUMERIC_OPCODE_13` | 13 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `device.accelmgr` | `NUMERIC_OPCODE_14` | 14 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `device.accelmgr` | `NUMERIC_OPCODE_15` | 15 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `device.accelmgr` | `NUMERIC_OPCODE_16` | 16 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `device.accelmgr` | `NUMERIC_OPCODE_17` | 17 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `device.inputmgr` | `BH_INPUT_SERVICE_OP_DRAIN` | UNRESOLVED | `REVIEW_REQUIRED` | `UNKNOWN` | `EVIDENCE_FOUND` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `device_power` | `BH_PWR_OP_GET_CAPABILITIES` | 1 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `device_power` | `BH_PWR_OP_GET_BATTERY_INFO` | 2 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `device_power` | `BH_PWR_OP_GET_CHARGER_INFO` | 3 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `device_power` | `BH_PWR_OP_SET_CHARGING_POLICY` | 4 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `device_power` | `BH_PWR_OP_GET_THERMAL_INFO` | 5 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `device_power` | `BH_PWR_OP_GET_POWER_STATUS` | 6 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `device_power` | `BH_PWR_OP_SET_POWER_PROFILE` | 7 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `device_power` | `BH_PWR_OP_REQUEST_SUSPEND` | 8 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `device_power` | `BH_PWR_OP_SIGNAL_WAKE` | 9 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `device_power` | `BH_PWR_OP_ACQUIRE_WAKE_LOCK` | 10 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `device_power` | `BH_PWR_OP_RELEASE_WAKE_LOCK` | 11 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `device_power` | `BH_PWR_OP_POLL_EVENT` | 12 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `device_power` | `BH_PWR_OP_SIM_INJECT` | 13 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `device_power` | `BH_PWR_OP_GET_THERMAL_SUMMARY` | 14 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `device_power` | `BH_PWR_OP_GET_THERMAL_ZONE` | 15 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `devmgr` | `DEVMGR_OP_HOTPLUG_DEVICE` | 1 | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` |
| `devmgr` | `DEVMGR_OP_BIND_DRIVER` | 2 | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` |
| `devmgr` | `DEVMGR_OP_REMOVE_DEVICE` | 3 | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` |
| `devmgr` | `DEVMGR_OP_RESET_DEVICE` | 4 | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` |
| `devmgr` | `DEVMGR_OP_QUERY_DEVICE` | 5 | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` |
| `devmgr` | `DEVMGR_OP_UNBIND_DRIVER` | 6 | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` |
| `devmgr` | `DEVMGR_OP_SUSPEND_DEVICE` | 7 | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` |
| `devmgr` | `DEVMGR_OP_RESUME_DEVICE` | 8 | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` |
| `devmgr` | `DEVMGR_OP_REPORT_FAULT` | 9 | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` |
| `devmgr` | `DEVMGR_OP_RECOVER_DEVICE` | 10 | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` |
| `mobile` | `BH_TEL_OP_GET_MODEM_INFO` | 1 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `mobile` | `BH_TEL_OP_GET_SIM_STATUS` | 2 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `mobile` | `BH_TEL_OP_UNLOCK_SIM` | 3 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `mobile` | `BH_TEL_OP_GET_REG_STATUS` | 4 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `mobile` | `BH_TEL_OP_GET_SIGNAL` | 5 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `mobile` | `BH_TEL_OP_SET_AIRPLANE_MODE` | 6 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `mobile` | `BH_TEL_OP_DIAL_CALL` | 7 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `mobile` | `BH_TEL_OP_ANSWER_CALL` | 8 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `mobile` | `BH_TEL_OP_HANGUP_CALL` | 9 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `mobile` | `BH_TEL_OP_GET_CALL_STATE` | 10 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `mobile` | `BH_TEL_OP_SEND_SMS` | 11 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `mobile` | `BH_TEL_OP_RECV_SMS` | 12 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `mobile` | `BH_TEL_OP_CONNECT_DATA` | 13 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `mobile` | `BH_TEL_OP_DISCONNECT_DATA` | 14 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `mobile` | `BH_TEL_OP_GET_DATA_SESSION` | 15 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `mobile` | `BH_TEL_OP_RESTART_MODEM` | 16 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `mobile` | `BH_TEL_OP_SEND_SMS_CHUNK` | 17 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `mobile` | `BH_TEL_OP_RECV_SMS_CHUNK` | 18 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `namesvc` | `BHARAT_NAMESVC_OP_REGISTER` | 1 | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `UNKNOWN` | `UNKNOWN` |
| `namesvc` | `BHARAT_NAMESVC_OP_LOOKUP` | 2 | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `UNKNOWN` | `UNKNOWN` |
| `namesvc` | `BHARAT_NAMESVC_OP_UNREGISTER` | 3 | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `UNKNOWN` | `UNKNOWN` |
| `namesvc` | `BHARAT_NAMESVC_OP_LIST_INTERFACES` | 4 | `UNKNOWN` | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `netstack` | `NETSTACK_OP_SOCKET_CREATE` | 1 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` | `UNKNOWN` |
| `process_manager` | `PM_OP_CREATE` | 1 | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `UNKNOWN` | `EVIDENCE_FOUND` | `UNKNOWN` |
| `process_manager` | `PM_OP_START` | 2 | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `UNKNOWN` |
| `process_manager` | `PM_OP_STOP` | 3 | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `UNKNOWN` |
| `process_manager` | `PM_OP_QUERY` | 4 | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `UNKNOWN` |
| `process_manager` | `BH_PM_OP_QUERY_V1` | 17 | `REVIEW_REQUIRED` | `UNKNOWN` | `EVIDENCE_FOUND` | `UNKNOWN` | `UNKNOWN` |
| `process_manager` | `BH_PM_OP_REQUEST_TERMINATE_V1` | 18 | `REVIEW_REQUIRED` | `UNKNOWN` | `EVIDENCE_FOUND` | `UNKNOWN` | `UNKNOWN` |
| `process_manager` | `BH_PM_OP_WAIT_V1` | 19 | `REVIEW_REQUIRED` | `UNKNOWN` | `EVIDENCE_FOUND` | `UNKNOWN` | `UNKNOWN` |
| `process_manager` | `BH_PM_OP_REAP_V1` | 20 | `REVIEW_REQUIRED` | `UNKNOWN` | `EVIDENCE_FOUND` | `UNKNOWN` | `UNKNOWN` |
| `process_manager` | `BH_PM_OP_REGISTER_EXECUTABLE_V1` | 21 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `security.crypto` | `CRYPTO_OP_GET_RANDOM` | 0 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `security.crypto` | `CRYPTO_OP_HASH_BUFFER` | 1 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `security.crypto` | `CRYPTO_OP_SEAL` | 2 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `security.crypto` | `CRYPTO_OP_UNSEAL` | 3 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `security.crypto` | `CRYPTO_OP_ZEROIZE_KEY` | 4 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `security.crypto` | `CRYPTO_OP_AEAD_OPEN` | UNRESOLVED | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `security.crypto` | `CRYPTO_OP_AEAD_SEAL` | UNRESOLVED | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `security.crypto` | `CRYPTO_OP_ENCRYPT_DUMP` | UNRESOLVED | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `security.crypto` | `CRYPTO_OP_HASH_FINAL` | UNRESOLVED | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `security.crypto` | `CRYPTO_OP_HASH_INIT` | UNRESOLVED | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `security.crypto` | `CRYPTO_OP_HASH_UPDATE` | UNRESOLVED | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `security.crypto` | `CRYPTO_OP_KEY_CREATE` | UNRESOLVED | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `security.crypto` | `CRYPTO_OP_KEY_DESTROY` | UNRESOLVED | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `security.crypto` | `CRYPTO_OP_SIGN` | UNRESOLVED | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `security.crypto` | `CRYPTO_OP_VERIFY` | UNRESOLVED | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `servicemgr` | `SM_OP_REGISTER` | 1 | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` |
| `servicemgr` | `SM_OP_START` | 2 | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` |
| `servicemgr` | `SM_OP_STOP` | 3 | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` |
| `servicemgr` | `SM_OP_QUERY` | 4 | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` |
| `servicemgr` | `SM_OP_HANDOFF_BEGIN` | 10 | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` |
| `servicemgr` | `SM_OP_HANDOFF_SERVICE` | 11 | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` |
| `servicemgr` | `SM_OP_HANDOFF_COMMIT` | 12 | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` | `EVIDENCE_FOUND` |
| `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_QUERY_PLANE_CAPABILITIES` | 3 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_REQUEST_DISPLAY_LEASE` | 4 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_ACKNOWLEDGE_LEASE_REVOCATION` | 5 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_RELEASE_DISPLAY_LEASE` | 6 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_CREATE_SURFACE` | 7 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_DESTROY_SURFACE` | 8 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_REGISTER_BUFFER` | 9 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_RELEASE_BUFFER` | 10 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_ATTACH_BUFFER` | 11 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_PRESENT_SURFACE` | 12 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_RETIRE_PRESENTATION` | 13 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_QUERY_PRESENTATION_STATUS` | 14 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_CREATE_BUFFER` | 15 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_PRESENT_REGION` | 16 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_DESTROY_WINDOW` | 19 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_NEXT_WINDOW_EVENTS` | 20 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_SET_TEXT_INPUT` | 21 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_QUERY_WINDOW` | 22 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_CONTROL_WINDOW` | 23 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_SET_DESKTOP_FRONT` | 24 | `REVIEW_REQUIRED` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_SET_THEME` | 25 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `system.filesystem` | `FS_IPC_OP_OPEN` | 1 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `system.filesystem` | `FS_IPC_OP_READ` | 2 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `system.filesystem` | `FS_IPC_OP_WRITE` | 3 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `system.filesystem` | `FS_IPC_OP_CLOSE` | 4 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `system.filesystem` | `FS_IPC_OP_LSEEK` | 5 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `telemetrymgr` | `TELEMETRYMGR_OP_REGISTER_METRIC` | 1 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `telemetrymgr` | `TELEMETRYMGR_OP_UPDATE_COUNTER` | 2 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `telemetrymgr` | `TELEMETRYMGR_OP_UPDATE_GAUGE` | 3 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `telemetrymgr` | `TELEMETRYMGR_OP_QUERY_METRIC` | 4 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `telemetrymgr` | `TELEMETRYMGR_OP_REQUEST_SNAPSHOT` | 5 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `telemetrymgr` | `TELEMETRYMGR_OP_RESET_METRIC` | 6 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `telemetrymgr` | `TELEMETRYMGR_OP_SHUTDOWN` | 7 | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` | `UNKNOWN` |
| `vm_manager` | `BH_VM_OP_DESTROY_SPACE_V1` | 17 | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `vm_manager` | `BH_VM_OP_UNMAP_V1` | 19 | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `vm_manager` | `BH_VM_OP_PROTECT_V1` | 20 | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `UNKNOWN` | `EVIDENCE_FOUND` |
| `vm_manager` | `BH_VM_OP_QUERY_V1` | 21 | `REVIEW_REQUIRED` | `REVIEW_REQUIRED` | `EVIDENCE_FOUND` | `UNKNOWN` | `EVIDENCE_FOUND` |

## Findings

| Code | Service | Operation | Status | Location | Detail |
|---|---|---|---|---|---|
| `MISSING_OPERATION_HANDLER` | `device.accelmgr` | `NUMERIC_OPCODE_1` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:35` | dispatch case has no statically resolved handler call |
| `MISSING_OPERATION_HANDLER` | `device.accelmgr` | `NUMERIC_OPCODE_10` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:35` | dispatch case has no statically resolved handler call |
| `MISSING_OPERATION_HANDLER` | `device.accelmgr` | `NUMERIC_OPCODE_11` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:35` | dispatch case has no statically resolved handler call |
| `MISSING_OPERATION_HANDLER` | `device.accelmgr` | `NUMERIC_OPCODE_12` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:35` | dispatch case has no statically resolved handler call |
| `MISSING_OPERATION_HANDLER` | `device.accelmgr` | `NUMERIC_OPCODE_13` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:35` | dispatch case has no statically resolved handler call |
| `MISSING_OPERATION_HANDLER` | `device.accelmgr` | `NUMERIC_OPCODE_14` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:35` | dispatch case has no statically resolved handler call |
| `MISSING_OPERATION_HANDLER` | `device.accelmgr` | `NUMERIC_OPCODE_15` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:35` | dispatch case has no statically resolved handler call |
| `MISSING_OPERATION_HANDLER` | `device.accelmgr` | `NUMERIC_OPCODE_16` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:35` | dispatch case has no statically resolved handler call |
| `MISSING_OPERATION_HANDLER` | `device.accelmgr` | `NUMERIC_OPCODE_17` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:35` | dispatch case has no statically resolved handler call |
| `MISSING_OPERATION_HANDLER` | `device.accelmgr` | `NUMERIC_OPCODE_2` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:35` | dispatch case has no statically resolved handler call |
| `MISSING_OPERATION_HANDLER` | `device.accelmgr` | `NUMERIC_OPCODE_3` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:35` | dispatch case has no statically resolved handler call |
| `MISSING_OPERATION_HANDLER` | `device.accelmgr` | `NUMERIC_OPCODE_4` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:35` | dispatch case has no statically resolved handler call |
| `MISSING_OPERATION_HANDLER` | `device.accelmgr` | `NUMERIC_OPCODE_5` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:35` | dispatch case has no statically resolved handler call |
| `MISSING_OPERATION_HANDLER` | `device.accelmgr` | `NUMERIC_OPCODE_6` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:35` | dispatch case has no statically resolved handler call |
| `MISSING_OPERATION_HANDLER` | `device.accelmgr` | `NUMERIC_OPCODE_7` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:35` | dispatch case has no statically resolved handler call |
| `MISSING_OPERATION_HANDLER` | `device.accelmgr` | `NUMERIC_OPCODE_8` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:35` | dispatch case has no statically resolved handler call |
| `MISSING_OPERATION_HANDLER` | `device.accelmgr` | `NUMERIC_OPCODE_9` | `REVIEW_REQUIRED` | `core/services/device/accelmgr/main.c:35` | dispatch case has no statically resolved handler call |
| `UNRESOLVED_OPCODE` | `device.inputmgr` | `BH_INPUT_SERVICE_OP_DRAIN` | `REVIEW_REQUIRED` | `core/services/device/inputmgr/service.c:252` | opcode symbol was not resolved from a checked-in contract header or macro |
| `UNRESOLVED_OPCODE` | `device.inputmgr` | `BH_INPUT_SERVICE_OP_NOTIFY_READER` | `REVIEW_REQUIRED` | `core/services/device/inputmgr/service.c:252` | opcode symbol was not resolved from a checked-in contract header or macro |
| `UNRESOLVED_OPCODE` | `device.inputmgr` | `BH_INPUT_SERVICE_OP_PROVIDE_DEVICE` | `REVIEW_REQUIRED` | `core/services/device/inputmgr/service.c:252` | opcode symbol was not resolved from a checked-in contract header or macro |
| `UNRESOLVED_OPCODE` | `device.inputmgr` | `BH_INPUT_SERVICE_OP_PROVIDE_QUEUE` | `REVIEW_REQUIRED` | `core/services/device/inputmgr/service.c:252` | opcode symbol was not resolved from a checked-in contract header or macro |
| `CONTRACT_OPERATION_NOT_DISPATCHED` | `device_power` | `BH_PWR_OP_SIM_INJECT` | `REVIEW_REQUIRED` | `interface/contracts/power/bharat_battery_v1.h:87` | contract header declares this opcode but no supported production dispatch case was found |
| `AUTHORIZATION_DESCRIPTOR_NOT_IN_DISPATCH_PATH` | `namesvc` | `BHARAT_NAMESVC_OP_LOOKUP` | `REVIEW_REQUIRED` | `core/services/namesvc/src/ipc_auth.c:9` | an authorization descriptor exists for this opcode but its table is not referenced by the production dispatch path |
| `AUTHORIZATION_DESCRIPTOR_NOT_IN_DISPATCH_PATH` | `namesvc` | `BHARAT_NAMESVC_OP_REGISTER` | `REVIEW_REQUIRED` | `core/services/namesvc/src/ipc_auth.c:14` | an authorization descriptor exists for this opcode but its table is not referenced by the production dispatch path |
| `AUTHORIZATION_DESCRIPTOR_NOT_IN_DISPATCH_PATH` | `namesvc` | `BHARAT_NAMESVC_OP_UNREGISTER` | `REVIEW_REQUIRED` | `core/services/namesvc/src/ipc_auth.c:19` | an authorization descriptor exists for this opcode but its table is not referenced by the production dispatch path |
| `AUTHORIZATION_DESCRIPTOR_NOT_IN_DISPATCH_PATH` | `namesvc` | `BHARAT_NAMESVC_OP_LIST_INTERFACES` | `REVIEW_REQUIRED` | `core/services/namesvc/src/ipc_auth.c:24` | an authorization descriptor exists for this opcode but its table is not referenced by the production dispatch path |
| `MISSING_OPERATION_HANDLER` | `namesvc` | `BHARAT_NAMESVC_OP_LIST_INTERFACES` | `REVIEW_REQUIRED` | `core/services/namesvc/src/ipc_dispatch.c:6` | dispatch case has no statically resolved handler call |
| `UNUSED_AUTHORIZATION_FUNCTION` | `namesvc` | `` | `REVIEW_REQUIRED` | `core/services/namesvc/src/ipc_auth.c:31` | authorization function namesvc_authorize exists but is not referenced by production dispatch code |
| `MISSING_OPERATION_HANDLER` | `netstack` | `NETSTACK_OP_SOCKET_RECV` | `REVIEW_REQUIRED` | `core/services/netstack/src/netstack_ipc.c:92` | dispatch case has no statically resolved handler call |
| `UNUSED_AUTHORIZATION_FUNCTION` | `netstack` | `` | `REVIEW_REQUIRED` | `core/services/netstack/src/netstack_ipc.c:92` | authorization function netstack_ipc_handle exists but is not referenced by production dispatch code |
| `CONTRACT_OPERATION_NOT_DISPATCHED` | `security.crypto` | `CRYPTO_OP_HASH_BUFFER` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/crypto/contract.h:14` | contract header declares this opcode but no supported production dispatch case was found |
| `CONTRACT_OPERATION_NOT_DISPATCHED` | `security.crypto` | `CRYPTO_OP_SEAL` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/crypto/contract.h:15` | contract header declares this opcode but no supported production dispatch case was found |
| `CONTRACT_OPERATION_NOT_DISPATCHED` | `security.crypto` | `CRYPTO_OP_UNSEAL` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/crypto/contract.h:16` | contract header declares this opcode but no supported production dispatch case was found |
| `CONTRACT_OPERATION_NOT_DISPATCHED` | `security.crypto` | `CRYPTO_OP_ZEROIZE_KEY` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/crypto/contract.h:17` | contract header declares this opcode but no supported production dispatch case was found |
| `UNRESOLVED_OPCODE` | `security.crypto` | `CRYPTO_OP_AEAD_OPEN` | `REVIEW_REQUIRED` | `core/services/security/crypto/dispatch.c:3` | opcode symbol was not resolved from a checked-in contract header or macro |
| `UNRESOLVED_OPCODE` | `security.crypto` | `CRYPTO_OP_AEAD_SEAL` | `REVIEW_REQUIRED` | `core/services/security/crypto/dispatch.c:3` | opcode symbol was not resolved from a checked-in contract header or macro |
| `UNRESOLVED_OPCODE` | `security.crypto` | `CRYPTO_OP_ENCRYPT_DUMP` | `REVIEW_REQUIRED` | `core/services/security/crypto/dispatch.c:3` | opcode symbol was not resolved from a checked-in contract header or macro |
| `UNRESOLVED_OPCODE` | `security.crypto` | `CRYPTO_OP_HASH_FINAL` | `REVIEW_REQUIRED` | `core/services/security/crypto/dispatch.c:3` | opcode symbol was not resolved from a checked-in contract header or macro |
| `UNRESOLVED_OPCODE` | `security.crypto` | `CRYPTO_OP_HASH_INIT` | `REVIEW_REQUIRED` | `core/services/security/crypto/dispatch.c:3` | opcode symbol was not resolved from a checked-in contract header or macro |
| `UNRESOLVED_OPCODE` | `security.crypto` | `CRYPTO_OP_HASH_UPDATE` | `REVIEW_REQUIRED` | `core/services/security/crypto/dispatch.c:3` | opcode symbol was not resolved from a checked-in contract header or macro |
| `UNRESOLVED_OPCODE` | `security.crypto` | `CRYPTO_OP_KEY_CREATE` | `REVIEW_REQUIRED` | `core/services/security/crypto/dispatch.c:3` | opcode symbol was not resolved from a checked-in contract header or macro |
| `UNRESOLVED_OPCODE` | `security.crypto` | `CRYPTO_OP_KEY_DESTROY` | `REVIEW_REQUIRED` | `core/services/security/crypto/dispatch.c:3` | opcode symbol was not resolved from a checked-in contract header or macro |
| `UNRESOLVED_OPCODE` | `security.crypto` | `CRYPTO_OP_SIGN` | `REVIEW_REQUIRED` | `core/services/security/crypto/dispatch.c:3` | opcode symbol was not resolved from a checked-in contract header or macro |
| `UNRESOLVED_OPCODE` | `security.crypto` | `CRYPTO_OP_VERIFY` | `REVIEW_REQUIRED` | `core/services/security/crypto/dispatch.c:3` | opcode symbol was not resolved from a checked-in contract header or macro |
| `CONTRACT_OPERATION_NOT_DISPATCHED` | `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_QUERY_PLANE_CAPABILITIES` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/display/bharat_display_broker_v2_types.h:7` | contract header declares this opcode but no supported production dispatch case was found |
| `CONTRACT_OPERATION_NOT_DISPATCHED` | `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_REQUEST_DISPLAY_LEASE` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/display/bharat_display_broker_v2_types.h:8` | contract header declares this opcode but no supported production dispatch case was found |
| `CONTRACT_OPERATION_NOT_DISPATCHED` | `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_ACKNOWLEDGE_LEASE_REVOCATION` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/display/bharat_display_broker_v2_types.h:9` | contract header declares this opcode but no supported production dispatch case was found |
| `CONTRACT_OPERATION_NOT_DISPATCHED` | `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_RELEASE_DISPLAY_LEASE` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/display/bharat_display_broker_v2_types.h:10` | contract header declares this opcode but no supported production dispatch case was found |
| `CONTRACT_OPERATION_NOT_DISPATCHED` | `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_CREATE_SURFACE` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/display/bharat_display_broker_v2_types.h:11` | contract header declares this opcode but no supported production dispatch case was found |
| `CONTRACT_OPERATION_NOT_DISPATCHED` | `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_DESTROY_SURFACE` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/display/bharat_display_broker_v2_types.h:12` | contract header declares this opcode but no supported production dispatch case was found |
| `CONTRACT_OPERATION_NOT_DISPATCHED` | `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_REGISTER_BUFFER` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/display/bharat_display_broker_v2_types.h:13` | contract header declares this opcode but no supported production dispatch case was found |
| `CONTRACT_OPERATION_NOT_DISPATCHED` | `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_RELEASE_BUFFER` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/display/bharat_display_broker_v2_types.h:14` | contract header declares this opcode but no supported production dispatch case was found |
| `CONTRACT_OPERATION_NOT_DISPATCHED` | `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_ATTACH_BUFFER` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/display/bharat_display_broker_v2_types.h:15` | contract header declares this opcode but no supported production dispatch case was found |
| `CONTRACT_OPERATION_NOT_DISPATCHED` | `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_PRESENT_SURFACE` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/display/bharat_display_broker_v2_types.h:16` | contract header declares this opcode but no supported production dispatch case was found |
| `CONTRACT_OPERATION_NOT_DISPATCHED` | `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_RETIRE_PRESENTATION` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/display/bharat_display_broker_v2_types.h:17` | contract header declares this opcode but no supported production dispatch case was found |
| `CONTRACT_OPERATION_NOT_DISPATCHED` | `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_QUERY_PRESENTATION_STATUS` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/display/bharat_display_broker_v2_types.h:18` | contract header declares this opcode but no supported production dispatch case was found |
| `CONTRACT_OPERATION_NOT_DISPATCHED` | `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_SET_THEME` | `REVIEW_REQUIRED` | `interface/include/bharat/uapi/display/bharat_display_broker_v2_types.h:29` | contract header declares this opcode but no supported production dispatch case was found |
| `MISSING_OPERATION_HANDLER` | `system.display_broker` | `BH_DISPLAY_BROKER_V2_OP_ENUMERATE_DISPLAYS` | `REVIEW_REQUIRED` | `core/services/system/display_broker/broker.c:438` | dispatch case has no statically resolved handler call |
| `AUTHORIZATION_DESCRIPTOR_NOT_IN_DISPATCH_PATH` | `vm_manager` | `BH_VM_OP_CREATE_SPACE_V1` | `REVIEW_REQUIRED` | `core/services/vm_manager/vm_manager.c:177` | an authorization descriptor exists for this opcode but its table is not referenced by the production dispatch path |
| `AUTHORIZATION_DESCRIPTOR_NOT_IN_DISPATCH_PATH` | `vm_manager` | `BH_VM_OP_DESTROY_SPACE_V1` | `REVIEW_REQUIRED` | `core/services/vm_manager/vm_manager.c:183` | an authorization descriptor exists for this opcode but its table is not referenced by the production dispatch path |
| `AUTHORIZATION_DESCRIPTOR_NOT_IN_DISPATCH_PATH` | `vm_manager` | `BH_VM_OP_MAP_V1` | `REVIEW_REQUIRED` | `core/services/vm_manager/vm_manager.c:189` | an authorization descriptor exists for this opcode but its table is not referenced by the production dispatch path |
| `AUTHORIZATION_DESCRIPTOR_NOT_IN_DISPATCH_PATH` | `vm_manager` | `BH_VM_OP_UNMAP_V1` | `REVIEW_REQUIRED` | `core/services/vm_manager/vm_manager.c:195` | an authorization descriptor exists for this opcode but its table is not referenced by the production dispatch path |
| `AUTHORIZATION_DESCRIPTOR_NOT_IN_DISPATCH_PATH` | `vm_manager` | `BH_VM_OP_PROTECT_V1` | `REVIEW_REQUIRED` | `core/services/vm_manager/vm_manager.c:201` | an authorization descriptor exists for this opcode but its table is not referenced by the production dispatch path |
| `AUTHORIZATION_DESCRIPTOR_NOT_IN_DISPATCH_PATH` | `vm_manager` | `BH_VM_OP_QUERY_V1` | `REVIEW_REQUIRED` | `core/services/vm_manager/vm_manager.c:207` | an authorization descriptor exists for this opcode but its table is not referenced by the production dispatch path |
| `UNUSED_AUTHORIZATION_FUNCTION` | `vm_manager` | `` | `REVIEW_REQUIRED` | `core/services/vm_manager/vm_manager.c:215` | authorization function vm_manager_authorize exists but is not referenced by production dispatch code |

## Duplicate Opcodes

None.

## Unresolved Dispatch Patterns

- `unresolved_opcode` `device.inputmgr` `core/services/device/inputmgr/service.c:258` (REVIEW_REQUIRED): opcode symbol was not resolved
- `unresolved_opcode` `device.inputmgr` `core/services/device/inputmgr/service.c:264` (REVIEW_REQUIRED): opcode symbol was not resolved
- `unresolved_opcode` `device.inputmgr` `core/services/device/inputmgr/service.c:268` (REVIEW_REQUIRED): opcode symbol was not resolved
- `unresolved_opcode` `device.inputmgr` `core/services/device/inputmgr/service.c:273` (REVIEW_REQUIRED): opcode symbol was not resolved
- `indirect_dispatch` `netmgr` `core/services/netmgr/src/ipc_dispatch.c:24` (REVIEW_REQUIRED): opcode-driven dispatch through an indirect callback or descriptor table is not resolved by this analyzer
- `unresolved_opcode` `security.crypto` `core/services/security/crypto/dispatch.c:11` (REVIEW_REQUIRED): opcode symbol was not resolved
- `unresolved_opcode` `security.crypto` `core/services/security/crypto/dispatch.c:13` (REVIEW_REQUIRED): opcode symbol was not resolved
- `unresolved_opcode` `security.crypto` `core/services/security/crypto/dispatch.c:15` (REVIEW_REQUIRED): opcode symbol was not resolved
- `unresolved_opcode` `security.crypto` `core/services/security/crypto/dispatch.c:17` (REVIEW_REQUIRED): opcode symbol was not resolved
- `unresolved_opcode` `security.crypto` `core/services/security/crypto/dispatch.c:19` (REVIEW_REQUIRED): opcode symbol was not resolved
- `unresolved_opcode` `security.crypto` `core/services/security/crypto/dispatch.c:21` (REVIEW_REQUIRED): opcode symbol was not resolved
- `unresolved_opcode` `security.crypto` `core/services/security/crypto/dispatch.c:23` (REVIEW_REQUIRED): opcode symbol was not resolved
- `unresolved_opcode` `security.crypto` `core/services/security/crypto/dispatch.c:25` (REVIEW_REQUIRED): opcode symbol was not resolved
- `unresolved_opcode` `security.crypto` `core/services/security/crypto/dispatch.c:27` (REVIEW_REQUIRED): opcode symbol was not resolved
- `unresolved_opcode` `security.crypto` `core/services/security/crypto/dispatch.c:29` (REVIEW_REQUIRED): opcode symbol was not resolved

## Upstream / External Evidence

- Guest execution evidence: `NOT_RUN`
- Hardware execution evidence: `NOT_RUN`
- Services catalog: `EVIDENCE_FOUND`
- Policy exemptions configured: `0`

## Known Limitations

- Static source analysis does not prove runtime authorization correctness.
- Authorization helpers, callbacks and conditional control flow may be only partly resolved.
- Indirect dispatch through a function pointer or descriptor table is reported as REVIEW_REQUIRED and not expanded.
- A registered handler does not imply complete semantics or capability enforcement.
- Guest and hardware execution evidence remain NOT_RUN; no native build or emulator execution is performed.
- Public-operation exemptions are recognized only from an explicit policy file under interface/contracts with an existing authority document.
