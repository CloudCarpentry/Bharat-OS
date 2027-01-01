---
title: Device Manager (devmgr) Contract
status: Accepted
owner: Services & Platform Working Group
last_updated: 2026-12-29
tags:
  - docs
  - architecture
  - devmgr
  - security
see_also:
  - README.md
  - ../roadmap/CORE-SERVICES-ROADMAP.md
  - ../../interface/include/bharat/uapi/devmgr/contract.h
---
# Device Manager (devmgr) Contract

### Contract Status
- **Spec**: Documented and versioned (`interface/include/bharat/uapi/devmgr/contract.h`, `DEVMGR_INTERFACE_VERSION_V1`, Rev 2)
- **Implemented**: Authenticated IPC envelope validation, generation-tagged inventory, fail-closed driver/power backends, and full lifecycle state machine in `core/services/devmgr/`
- **Validated**: Host unit tests (`devmgr_msg`) and native `core/lib/ipc` wire-path integration tests (`host_test_devmgr`); QEMU runtime boot qualification and hardware driver backends remain pending (`PARTIAL` in `interface/contracts/implementation_maturity.json`)

## Purpose
This document defines the role, security contract, lifecycle state machine, and architectural boundary of the Device Manager (`devmgr`) in Bharat-OS. `devmgr` is the userland service-level policy orchestrator for hardware device inventory and driver lifecycle, operating strictly outside the kernel and outside direct hardware control paths.

## Architectural Boundary
- `devmgr` never accesses MMIO registers, maps device memory directly, or services hardware IRQs.
- Lower-level HAL/platform discovery and driver components own hardware control mechanisms; `devmgr` consumes authenticated descriptors/events and orchestrates inventory, access control, binding, fault reporting, and power transitions through explicit backend adapters (`devmgr_driver_backend_ops_t`).
- When no real driver or power backend is installed, every mutating hardware-facing operation (`BIND_DRIVER`, `UNBIND_DRIVER`, `RESET_DEVICE`, `SUSPEND_DEVICE`, `RESUME_DEVICE`) fails closed with `BHARAT_IPC_STATUS_ERR_UNSUPPORTED`. `devmgr` never simulates successful binding or power transitions.

## Authorization and Trust Model
- Every IPC request is authenticated exclusively through the kernel-delivered `bh_ipc_receive_envelope_v1_t` (`bharat_ipc_recv_envelope_ex` / `bh_service_poll_once`).
- Untrusted wire header integers (`header.capability_transfer`, `header.reply_endpoint`) and caller-supplied payload identifiers are never trusted as authorization or reply channels.
- Required envelope fields:
  - `BH_IPC_ENVELOPE_F_SENDER_PROCESS_OBJECT` (`sender_process_object_id != 0`)
  - `BH_IPC_ENVELOPE_F_AUTHORITY_CAP` (`authority_cap != 0`)
- Capability validation (`bharat_cap_validate`) enforces:
  - Object type `BHARAT_CAP_OBJ_DEVICE`
  - Required rights: `BH_CAP_RIGHT_QUERY` for `DEVMGR_OP_QUERY_DEVICE`, `BH_CAP_RIGHT_WRITE` for registration, binding, unbinding, reset, power, fault, recovery, and removal
  - Owner principal match against `envelope.sender_process_object_id` (prevents spoofed client identity)
  - Object-scope identity match against the target `device_registry_id` (prevents cross-device escalation)
- Every reply uses `envelope.reply_send_cap`, and both `reply_send_cap` and `authority_cap` are closed deterministically after request handling, with bounded retry tracking on `ERR_BUSY`/`ERR_TIMEOUT`.

## Wire Contract (Rev 2)
All request and response structs in `interface/include/bharat/uapi/devmgr/contract.h` are fixed-width, pointer-free, compile-time size-asserted, and fit within the 72-byte non-RTOS `BHARAT_IPC_CONTRACT_PAYLOAD_MAX` ceiling:

| Opcode | Name | Request Struct | Response Struct | Required Right |
|---|---|---|---|---|
| 1 | `DEVMGR_OP_HOTPLUG_DEVICE` | `devmgr_req_hotplug_t` (72B) | `devmgr_resp_hotplug_t` (16B) | `BH_CAP_RIGHT_WRITE` |
| 2 | `DEVMGR_OP_BIND_DRIVER` | `devmgr_req_bind_t` (32B) | `devmgr_resp_status_t` (16B) | `BH_CAP_RIGHT_WRITE` |
| 3 | `DEVMGR_OP_REMOVE_DEVICE` | `devmgr_req_remove_t` (8B) | `devmgr_resp_status_t` (16B) | `BH_CAP_RIGHT_WRITE` |
| 4 | `DEVMGR_OP_RESET_DEVICE` | `devmgr_req_device_op_t` (16B) | `devmgr_resp_status_t` (16B) | `BH_CAP_RIGHT_WRITE` |
| 5 | `DEVMGR_OP_QUERY_DEVICE` | `devmgr_req_device_op_t` (16B) | `devmgr_resp_query_t` (72B) | `BH_CAP_RIGHT_QUERY` |
| 6 | `DEVMGR_OP_UNBIND_DRIVER` | `devmgr_req_device_op_t` (16B) | `devmgr_resp_status_t` (16B) | `BH_CAP_RIGHT_WRITE` |
| 7 | `DEVMGR_OP_SUSPEND_DEVICE` | `devmgr_req_device_op_t` (16B) | `devmgr_resp_status_t` (16B) | `BH_CAP_RIGHT_WRITE` |
| 8 | `DEVMGR_OP_RESUME_DEVICE` | `devmgr_req_device_op_t` (16B) | `devmgr_resp_status_t` (16B) | `BH_CAP_RIGHT_WRITE` |
| 9 | `DEVMGR_OP_REPORT_FAULT` | `devmgr_req_device_op_t` (16B) | `devmgr_resp_status_t` (16B) | `BH_CAP_RIGHT_WRITE` |
| 10 | `DEVMGR_OP_RECOVER_DEVICE` | `devmgr_req_device_op_t` (16B) | `devmgr_resp_status_t` (16B) | `BH_CAP_RIGHT_WRITE` |

## Device Lifecycle State Machine
```text
DISCOVERED -> AVAILABLE -> BINDING -> BOUND -> SUSPENDING -> SUSPENDED -> RESUMING -> BOUND
                                       |  |
                                       |  +-> REMOVING -> REMOVED
                                       +-> FAILED -> AVAILABLE
```
- **Stale Handle Protection**: Each slot maintains a monotonically incremented `generation` counter bumped on allocation, removal, and service restart. Requests specifying an `expected_generation` that does not match fail with `BHARAT_STATUS_ERR_BAD_STATE`; removed IDs fail with `BHARAT_IPC_STATUS_ERR_NOT_FOUND`.
- **Safe Rollback**: Unsupported bind/suspend/resume returns cleanly to the previous stable state (`AVAILABLE` / `BOUND` / `SUSPENDED`); hard backend failures clear binding metadata, record `last_fault_code` and `fault_count`, and transition to `FAILED`.
- **Safe Removal**: Removal of a bound device invokes backend `unbind()` and authority `revoke_device()` before clearing the slot and incrementing its generation.
