# Common Product Blockers (BH-DEL-015A)

- Source revision: `b08be5c8fc1f8d633bbfc269fee20192c0661469`
- Input checksum: `430694f2079fff8daefb8b85af325b01810f10fbb9b9743e20edd4610b09280a`
- Advisory only: `True`

> This report is analytical evidence derived from repository configuration only. RESOLVED proves component resolution for the declared board and profiles; it does not prove the product was built, booted, emulator-qualified, hardware-qualified or is production-ready. No build, emulator or hardware test was executed to produce this report.

> Ranking is analytical advice based on the number of distinct affected products and affected configurations. It is not an estimate of implementation effort, schedule, or product completion.

## Ranked Engineering Backlog (analytical advice)

| Rank | Blocker | Category | Component | Affected products | Configurations | Boards | Requires first |
|---|---|---|---|---|---|---|---|
| 1 | missing_evidence:missing_boot_evidence:memory_protection | missing_boot_evidence | memory_protection | 10 | 12 | hifive1_rev_b, qemu-virt-arm64, qemu-virt-riscv32, qemu-virt-x86_64, renode-cortex-a53, virt | False |
| 2 | missing_evidence:missing_boot_evidence:privilege_checks | missing_boot_evidence | privilege_checks | 10 | 12 | hifive1_rev_b, qemu-virt-arm64, qemu-virt-riscv32, qemu-virt-x86_64, renode-cortex-a53, virt | False |
| 3 | unsupported_hardware:cpu_count_limit:requires:4 | cpu_count_limit | - | 7 | 28 | hifive1_rev_b, mps3-an536, renode-cortex-a53, stm32f407_discovery | False |
| 4 | missing_evidence:missing_boot_evidence:capability_checks | missing_boot_evidence | capability_checks | 6 | 7 | hifive1_rev_b, qemu-virt-riscv32, renode-cortex-a53 | False |
| 5 | unsupported_hardware:architecture_incompatible:arm64 | architecture_incompatible | - | 5 | 35 | hifive1_rev_b, mps3-an536, qemu-virt-arm32, qemu-virt-riscv32, qemu-virt-x86_64, stm32f407_discovery, virt | False |
| 6 | unsupported_hardware:memory_model_incompatible:MMU_FULL | memory_model_incompatible | - | 5 | 25 | hifive1_rev_b, mps3-an536, qemu-virt-arm32, qemu-virt-riscv32, stm32f407_discovery | False |
| 7 | unsupported_hardware:memory_model_incompatible:MMU_LITE | memory_model_incompatible | - | 5 | 20 | hifive1_rev_b, mps3-an536, renode-cortex-a53, stm32f407_discovery | False |
| 8 | unsupported_hardware:memory_capacity_limit:kernel_ram_kib:8192 | memory_capacity_limit | - | 5 | 10 | hifive1_rev_b, stm32f407_discovery | False |
| 9 | missing_evidence:missing_boot_evidence:monotonic_time | missing_boot_evidence | monotonic_time | 5 | 6 | hifive1_rev_b, qemu-virt-riscv32, renode-cortex-a53 | False |
| 10 | missing_evidence:missing_boot_evidence:program_restart | missing_boot_evidence | program_restart | 5 | 6 | hifive1_rev_b, qemu-virt-riscv32, renode-cortex-a53 | False |
| 11 | missing_evidence:missing_boot_evidence:rt_task | missing_boot_evidence | rt_task | 5 | 6 | hifive1_rev_b, qemu-virt-riscv32, renode-cortex-a53 | False |
| 12 | missing_evidence:missing_boot_evidence:watchdog | missing_boot_evidence | watchdog | 5 | 6 | hifive1_rev_b, qemu-virt-riscv32, renode-cortex-a53, virt | True |
| 13 | missing_evidence:missing_boot_evidence:serial_pl011 | missing_boot_evidence | serial_pl011 | 4 | 4 | renode-cortex-a53 | False |
| 14 | unsupported_hardware:architecture_incompatible:x86_64 | architecture_incompatible | - | 3 | 24 | hifive1_rev_b, mps3-an536, qemu-virt-arm32, qemu-virt-arm64, qemu-virt-riscv32, renode-cortex-a53, stm32f407_discovery, virt | False |
| 15 | unsupported_hardware:memory_capacity_limit:ram_kib:524288 | memory_capacity_limit | - | 3 | 12 | hifive1_rev_b, mps3-an536, qemu-virt-riscv32, stm32f407_discovery | False |
| 16 | unsupported_hardware:memory_capacity_limit:kernel_ram_kib:16384 | memory_capacity_limit | - | 3 | 6 | hifive1_rev_b, stm32f407_discovery | False |
| 17 | unsupported_hardware:memory_capacity_limit:kernel_ram_kib:2048 | memory_capacity_limit | - | 3 | 6 | hifive1_rev_b, stm32f407_discovery | False |
| 18 | unsupported_hardware:memory_capacity_limit:ram_kib:131072 | memory_capacity_limit | - | 3 | 6 | hifive1_rev_b, stm32f407_discovery | False |
| 19 | unsupported_hardware:memory_capacity_limit:ram_kib:65536 | memory_capacity_limit | - | 3 | 6 | hifive1_rev_b, stm32f407_discovery | False |
| 20 | missing_evidence:missing_boot_evidence:program_limits | missing_boot_evidence | program_limits | 3 | 3 | renode-cortex-a53 | False |
| 21 | missing_evidence:missing_boot_evidence:sensor_hub | missing_boot_evidence | sensor_hub | 3 | 3 | renode-cortex-a53, virt | True |
| 22 | missing_evidence:missing_boot_evidence:service_supervision | missing_boot_evidence | service_supervision | 3 | 3 | renode-cortex-a53, virt | False |
| 23 | missing_evidence:missing_boot_evidence:virtio_net | missing_boot_evidence | virtio_net | 3 | 3 | qemu-virt-x86_64, virt | False |
| 24 | unsupported_hardware:hardware_capability:watchdog | hardware_capability_missing | watchdog_6300esb | 3 | 3 | renode-cortex-a53 | False |
| 25 | wrong_pack:component_dependency_missing:watchdog: needs watchdog_6300esb, which the image does not have (required by the pack) | component_dependency_missing | watchdog | 3 | 3 | renode-cortex-a53 | True |
| 26 | unsupported_hardware:architecture_incompatible:riscv64 | architecture_incompatible | - | 2 | 16 | hifive1_rev_b, mps3-an536, qemu-virt-arm32, qemu-virt-arm64, qemu-virt-riscv32, qemu-virt-x86_64, renode-cortex-a53, stm32f407_discovery | False |
| 27 | unsupported_hardware:memory_capacity_limit:ram_kib:1048576 | memory_capacity_limit | - | 2 | 10 | hifive1_rev_b, mps3-an536, qemu-virt-arm32, qemu-virt-riscv32, stm32f407_discovery | False |
| 28 | unfinished:missing_component_implementation:modbus | missing_component_implementation | modbus | 2 | 5 | hifive1_rev_b, qemu-virt-arm64, qemu-virt-riscv32, renode-cortex-a53, virt | False |
| 29 | missing_evidence:missing_boot_evidence:watchdog_6300esb | missing_boot_evidence | watchdog_6300esb | 2 | 3 | hifive1_rev_b, qemu-virt-riscv32, virt | False |
| 30 | missing_evidence:missing_boot_evidence:actuator_manager | missing_boot_evidence | actuator_manager | 2 | 2 | renode-cortex-a53 | True |
| 31 | missing_evidence:missing_boot_evidence:machine_controller | missing_boot_evidence | machine_controller | 2 | 2 | renode-cortex-a53 | True |
| 32 | unsupported_hardware:architecture_incompatible:riscv32 | architecture_incompatible | - | 1 | 6 | mps3-an536, qemu-virt-arm32, qemu-virt-arm64, qemu-virt-x86_64, renode-cortex-a53, stm32f407_discovery | False |
| 33 | unsupported_hardware:hardware_capability:network | hardware_capability_missing | - | 1 | 4 | hifive1_rev_b, mps3-an536, renode-cortex-a53, stm32f407_discovery | False |
| 34 | unsupported_hardware:memory_model_incompatible:MPU_ONLY | memory_model_incompatible | - | 1 | 4 | hifive1_rev_b, qemu-virt-arm64, qemu-virt-x86_64, renode-cortex-a53 | False |
| 35 | missing_evidence:missing_acceptance_evidence:energy_logger | missing_acceptance_evidence | energy_logger | 1 | 3 | hifive1_rev_b, qemu-virt-riscv32, virt | True |
| 36 | unfinished:missing_component_implementation:energy_logger | missing_component_implementation | energy_logger | 1 | 3 | hifive1_rev_b, qemu-virt-riscv32, virt | False |
| 37 | unsupported_hardware:cpu_count_limit:requires:2 | cpu_count_limit | - | 1 | 3 | hifive1_rev_b, renode-cortex-a53, stm32f407_discovery | False |
| 38 | missing_evidence:missing_boot_evidence:can_core | missing_boot_evidence | can_core | 1 | 2 | qemu-virt-arm64, renode-cortex-a53 | False |
| 39 | missing_evidence:missing_boot_evidence:gpio_core | missing_boot_evidence | gpio_core | 1 | 2 | qemu-virt-arm64, renode-cortex-a53 | False |
| 40 | missing_evidence:missing_boot_evidence:serial_ns16550 | missing_boot_evidence | serial_ns16550 | 1 | 2 | hifive1_rev_b, qemu-virt-riscv32 | False |
| 41 | missing_evidence:missing_boot_evidence:serial_sifive | missing_boot_evidence | serial_sifive | 1 | 2 | hifive1_rev_b, qemu-virt-riscv32 | False |
| 42 | missing_evidence:missing_acceptance_evidence:vehicle_gateway | missing_acceptance_evidence | vehicle_gateway | 1 | 2 | qemu-virt-arm64, renode-cortex-a53 | True |
| 43 | missing_evidence:missing_boot_evidence:virt_can | missing_boot_evidence | virt_can | 1 | 2 | qemu-virt-arm64, renode-cortex-a53 | True |
| 44 | unfinished:missing_service_integration:can_manager | missing_service_integration | can_manager | 1 | 2 | qemu-virt-arm64, renode-cortex-a53 | True |
| 45 | unfinished:missing_component_implementation:guaranteed_execution_time | missing_component_implementation | guaranteed_execution_time | 1 | 2 | qemu-virt-arm64, renode-cortex-a53 | False |
| 46 | unfinished:missing_component_implementation:trusted_boot | missing_component_implementation | trusted_boot | 1 | 2 | qemu-virt-arm64, renode-cortex-a53 | False |
| 47 | unfinished:missing_component_implementation:uds | missing_component_implementation | uds | 1 | 2 | qemu-virt-arm64, renode-cortex-a53 | True |
| 48 | unfinished:missing_component_implementation:vehicle_gateway | missing_component_implementation | vehicle_gateway | 1 | 2 | qemu-virt-arm64, renode-cortex-a53 | True |
| 49 | missing_evidence:missing_boot_evidence:accelmgr | missing_boot_evidence | accelmgr | 1 | 1 | qemu-virt-x86_64 | True |
| 50 | missing_evidence:missing_boot_evidence:conveyor_simulator | missing_boot_evidence | conveyor_simulator | 1 | 1 | renode-cortex-a53 | True |
| 51 | missing_evidence:missing_acceptance_evidence:field_gateway | missing_acceptance_evidence | field_gateway | 1 | 1 | virt | True |
| 52 | missing_evidence:missing_acceptance_evidence:inference_server | missing_acceptance_evidence | inference_server | 1 | 1 | qemu-virt-x86_64 | True |
| 53 | missing_evidence:missing_acceptance_evidence:instrument_sequencer | missing_acceptance_evidence | instrument_sequencer | 1 | 1 | qemu-virt-x86_64 | True |
| 54 | missing_evidence:missing_boot_evidence:iommu | missing_boot_evidence | iommu | 1 | 1 | qemu-virt-x86_64 | False |
| 55 | missing_evidence:missing_boot_evidence:ipc_endpoints | missing_boot_evidence | ipc_endpoints | 1 | 1 | renode-cortex-a53 | False |
| 56 | missing_evidence:missing_boot_evidence:namesvc | missing_boot_evidence | namesvc | 1 | 1 | renode-cortex-a53 | False |
| 57 | missing_evidence:missing_boot_evidence:nvme | missing_boot_evidence | nvme | 1 | 1 | qemu-virt-x86_64 | False |
| 58 | missing_evidence:missing_boot_evidence:per_core_scheduler | missing_boot_evidence | per_core_scheduler | 1 | 1 | renode-cortex-a53 | False |
| 59 | missing_evidence:missing_boot_evidence:process_manager | missing_boot_evidence | process_manager | 1 | 1 | renode-cortex-a53 | True |
| 60 | missing_evidence:missing_boot_evidence:program_threads | missing_boot_evidence | program_threads | 1 | 1 | renode-cortex-a53 | False |
| 61 | missing_evidence:missing_boot_evidence:shared_memory | missing_boot_evidence | shared_memory | 1 | 1 | renode-cortex-a53 | False |
| 62 | missing_evidence:missing_boot_evidence:vm_manager | missing_boot_evidence | vm_manager | 1 | 1 | renode-cortex-a53 | True |
| 63 | missing_evidence:missing_boot_evidence:vm_test_client | missing_boot_evidence | vm_test_client | 1 | 1 | renode-cortex-a53 | True |
| 64 | unfinished:missing_component_implementation:field_gateway | missing_component_implementation | field_gateway | 1 | 1 | virt | True |
| 65 | unfinished:missing_component_implementation:inference_server | missing_component_implementation | inference_server | 1 | 1 | qemu-virt-x86_64 | True |
| 66 | unfinished:missing_component_implementation:instrument_sequencer | missing_component_implementation | instrument_sequencer | 1 | 1 | qemu-virt-x86_64 | False |
| 67 | unfinished:missing_component_implementation:mqtt | missing_component_implementation | mqtt | 1 | 1 | virt | True |
| 68 | unfinished:missing_service_integration:network_stack | missing_service_integration | network_stack | 1 | 1 | virt | False |
| 69 | unfinished:missing_component_implementation:scpi | missing_component_implementation | scpi | 1 | 1 | qemu-virt-x86_64 | False |

## Blocker Details

### `missing_evidence:missing_acceptance_evidence:energy_logger`

- Kind: `missing_evidence`
- Category: `missing_acceptance_evidence`
- Component: `energy_logger`
- Affected products (1): energy/monitoring
- Affected boards: hifive1_rev_b, qemu-virt-riscv32, virt
- Affected configurations (3): energy/monitoring@hifive1_rev_b, energy/monitoring@qemu-virt-riscv32, energy/monitoring@virt
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `True` (unfinished:missing_component_implementation:energy_logger)
- Evidence references: board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: CI QEMU boot contract targets: riscv32_edge_headless, riscv32_mmu_lite_headless, riscv32_mmu_lite_smp_headless, board_qualification: CI QEMU boot contract targets: riscv32_rtos_mpu_2p5m_headless, riscv32_rtos_mpu_3m_headless, riscv32_rtos_mpu_headless, riscv32_rtos_mpu_small_headless, riscv32_rtos_mpu_smp_fault_headless (+8 more)
- Reason examples:
  - energy_logger: the pack has no acceptance test for it

### `missing_evidence:missing_acceptance_evidence:field_gateway`

- Kind: `missing_evidence`
- Category: `missing_acceptance_evidence`
- Component: `field_gateway`
- Affected products (1): agriculture/gateway
- Affected boards: virt
- Affected configurations (1): agriculture/gateway@virt
- Direct dependencies: sensor_hub
- Transitive dependencies: service_supervision
- Requires first: `True` (missing_evidence:missing_boot_evidence:sensor_hub, missing_evidence:missing_boot_evidence:service_supervision, unfinished:missing_component_implementation:field_gateway)
- Evidence references: board_qualification: CI QEMU boot contract targets: riscv32_rtos_mpu_2p5m_headless, riscv32_rtos_mpu_3m_headless, riscv32_rtos_mpu_headless, riscv32_rtos_mpu_small_headless, riscv32_rtos_mpu_smp_fault_headless (+8 more)
- Reason examples:
  - field_gateway: the pack has no acceptance test for it

### `missing_evidence:missing_acceptance_evidence:inference_server`

- Kind: `missing_evidence`
- Category: `missing_acceptance_evidence`
- Component: `inference_server`
- Affected products (1): ai_compute/node
- Affected boards: qemu-virt-x86_64
- Affected configurations (1): ai_compute/node@qemu-virt-x86_64
- Direct dependencies: accelmgr
- Transitive dependencies: namesvc
- Requires first: `True` (missing_evidence:missing_boot_evidence:accelmgr, missing_evidence:missing_boot_evidence:namesvc, unfinished:missing_component_implementation:inference_server)
- Evidence references: board_qualification: CI QEMU boot contract targets: x86_64_desktop_gui, x86_64_desktop_headless, x86_64_desktop_headless_linux, x86_64_desktop_smp_fault_headless, x86_64_desktop_smp_headless (+3 more)
- Reason examples:
  - inference_server: the pack has no acceptance test for it

### `missing_evidence:missing_acceptance_evidence:instrument_sequencer`

- Kind: `missing_evidence`
- Category: `missing_acceptance_evidence`
- Component: `instrument_sequencer`
- Affected products (1): semiconductor/validation
- Affected boards: qemu-virt-x86_64
- Affected configurations (1): semiconductor/validation@qemu-virt-x86_64
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `True` (unfinished:missing_component_implementation:instrument_sequencer)
- Evidence references: board_qualification: CI QEMU boot contract targets: x86_64_desktop_gui, x86_64_desktop_headless, x86_64_desktop_headless_linux, x86_64_desktop_smp_fault_headless, x86_64_desktop_smp_headless (+3 more)
- Reason examples:
  - instrument_sequencer: the pack has no acceptance test for it

### `missing_evidence:missing_acceptance_evidence:vehicle_gateway`

- Kind: `missing_evidence`
- Category: `missing_acceptance_evidence`
- Component: `vehicle_gateway`
- Affected products (1): automotive/gateway
- Affected boards: qemu-virt-arm64, renode-cortex-a53
- Affected configurations (2): automotive/gateway@qemu-virt-arm64, automotive/gateway@renode-cortex-a53
- Direct dependencies: can_manager
- Transitive dependencies: can_core
- Requires first: `True` (missing_evidence:missing_boot_evidence:can_core, unfinished:missing_component_implementation:vehicle_gateway, unfinished:missing_service_integration:can_manager)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, board_qualification: CI QEMU boot contract targets: arm64_desktop_headless, arm64_desktop_headless_linux, arm64_desktop_smp_headless, arm64_industrial_conveyor_headless, arm64_industrial_monitor_headless (+6 more)
- Reason examples:
  - vehicle_gateway: the pack has no acceptance test for it

### `missing_evidence:missing_boot_evidence:accelmgr`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `accelmgr`
- Affected products (1): ai_compute/node
- Affected boards: qemu-virt-x86_64
- Affected configurations (1): ai_compute/node@qemu-virt-x86_64
- Direct dependencies: namesvc
- Transitive dependencies: none
- Requires first: `True` (missing_evidence:missing_boot_evidence:namesvc)
- Evidence references: board_qualification: CI QEMU boot contract targets: x86_64_desktop_gui, x86_64_desktop_headless, x86_64_desktop_headless_linux, x86_64_desktop_smp_fault_headless, x86_64_desktop_smp_headless (+3 more), source: core/services/device/accelmgr
- Reason examples:
  - accelmgr: is not shown at work by any boot test on qemu-virt-x86_64 with MMU_FULL and the full runtime (required by the pack)

### `missing_evidence:missing_boot_evidence:actuator_manager`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `actuator_manager`
- Affected products (2): industrial/automation, industrial/conveyor
- Affected boards: renode-cortex-a53
- Affected configurations (2): industrial/automation@renode-cortex-a53, industrial/conveyor@renode-cortex-a53
- Direct dependencies: service_supervision
- Transitive dependencies: none
- Requires first: `True` (missing_evidence:missing_boot_evidence:service_supervision)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, boot_marker: CONVEYOR: ACTUATOR_MANAGER_ENDS, drive off after, source: core/services/device/actuator_mgr
- Reason examples:
  - actuator_manager: is not shown at work by any boot test on renode-cortex-a53 with MMU_LITE and the static runtime (required by the pack)

### `missing_evidence:missing_boot_evidence:can_core`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `can_core`
- Affected products (1): automotive/gateway
- Affected boards: qemu-virt-arm64, renode-cortex-a53
- Affected configurations (2): automotive/gateway@qemu-virt-arm64, automotive/gateway@renode-cortex-a53
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, board_qualification: CI QEMU boot contract targets: arm64_desktop_headless, arm64_desktop_headless_linux, arm64_desktop_smp_headless, arm64_industrial_conveyor_headless, arm64_industrial_monitor_headless (+6 more), source: core/drivers/class/can
- Reason examples:
  - can_core: is not shown at work by any boot test on qemu-virt-arm64 with MMU_LITE and the static runtime (required by the pack)
  - can_core: is not shown at work by any boot test on renode-cortex-a53 with MMU_LITE and the static runtime (required by the pack)

### `missing_evidence:missing_boot_evidence:capability_checks`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `capability_checks`
- Affected products (6): automotive/gateway, energy/monitoring, industrial/automation, industrial/conveyor, industrial/monitor, mobile/smartphone_arm64
- Affected boards: hifive1_rev_b, qemu-virt-riscv32, renode-cortex-a53
- Affected configurations (7): automotive/gateway@renode-cortex-a53, energy/monitoring@hifive1_rev_b, energy/monitoring@qemu-virt-riscv32, industrial/automation@renode-cortex-a53, industrial/conveyor@renode-cortex-a53, industrial/monitor@renode-cortex-a53, mobile/smartphone_arm64@renode-cortex-a53
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: CI QEMU boot contract targets: riscv32_edge_headless, riscv32_mmu_lite_headless, riscv32_mmu_lite_smp_headless, boot_marker: RT_PROGRAMS: SHARED_MEMORY, boot_marker: USER_INIT: SHARED_MEMORY_OK, source: core/kernel/src/cap
- Reason examples:
  - capability_checks: is not shown at work by any boot test on hifive1_rev_b with MPU_ONLY and the static runtime (required by the pack)
  - capability_checks: is not shown at work by any boot test on qemu-virt-riscv32 with MPU_ONLY and the static runtime (required by the pack)
  - capability_checks: is not shown at work by any boot test on renode-cortex-a53 with MMU_FULL and the full runtime (required by the pack)
  - capability_checks: is not shown at work by any boot test on renode-cortex-a53 with MMU_LITE and the static runtime (required by the pack)

### `missing_evidence:missing_boot_evidence:conveyor_simulator`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `conveyor_simulator`
- Affected products (1): industrial/conveyor
- Affected boards: renode-cortex-a53
- Affected configurations (1): industrial/conveyor@renode-cortex-a53
- Direct dependencies: machine_controller
- Transitive dependencies: actuator_manager, sensor_hub, service_supervision
- Requires first: `True` (missing_evidence:missing_boot_evidence:actuator_manager, missing_evidence:missing_boot_evidence:machine_controller, missing_evidence:missing_boot_evidence:sensor_hub, missing_evidence:missing_boot_evidence:service_supervision)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, boot_marker: CONVEYOR: SAFE, source: experience/apps/conveyor_simulator
- Reason examples:
  - conveyor_simulator: is not shown at work by any boot test on renode-cortex-a53 with MMU_LITE and the static runtime (required by the pack)

### `missing_evidence:missing_boot_evidence:gpio_core`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `gpio_core`
- Affected products (1): industrial/automation
- Affected boards: qemu-virt-arm64, renode-cortex-a53
- Affected configurations (2): industrial/automation@qemu-virt-arm64, industrial/automation@renode-cortex-a53
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, board_qualification: CI QEMU boot contract targets: arm64_desktop_headless, arm64_desktop_headless_linux, arm64_desktop_smp_headless, arm64_industrial_conveyor_headless, arm64_industrial_monitor_headless (+6 more), source: core/drivers/bus/gpio
- Reason examples:
  - gpio_core: is not shown at work by any boot test on qemu-virt-arm64 with MMU_LITE and the static runtime (required by the pack)
  - gpio_core: is not shown at work by any boot test on renode-cortex-a53 with MMU_LITE and the static runtime (required by the pack)

### `missing_evidence:missing_boot_evidence:iommu`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `iommu`
- Affected products (1): ai_compute/node
- Affected boards: qemu-virt-x86_64
- Affected configurations (1): ai_compute/node@qemu-virt-x86_64
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: CI QEMU boot contract targets: x86_64_desktop_gui, x86_64_desktop_headless, x86_64_desktop_headless_linux, x86_64_desktop_smp_fault_headless, x86_64_desktop_smp_headless (+3 more), source: core/kernel/src/mm/iommu/iommu.c, source: core/kernel/src/mm/iommu/iommu_device.c, source: core/kernel/src/mm/iommu/iommu_domain.c, source: core/kernel/src/mm/iommu/iommu_fault.c, source: core/kernel/src/mm/iommu/iommu_map.c
- Reason examples:
  - iommu: is not shown at work by any boot test on qemu-virt-x86_64 with MMU_FULL and the full runtime (required by the pack)

### `missing_evidence:missing_boot_evidence:ipc_endpoints`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `ipc_endpoints`
- Affected products (1): mobile/smartphone_arm64
- Affected boards: renode-cortex-a53
- Affected configurations (1): mobile/smartphone_arm64@renode-cortex-a53
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, boot_marker: NAMESVC_READY, boot_marker: RT_PROGRAMS: RUNNING, source: core/kernel/src/ipc
- Reason examples:
  - ipc_endpoints: is not shown at work by any boot test on renode-cortex-a53 with MMU_FULL and the full runtime (required by the pack)

### `missing_evidence:missing_boot_evidence:machine_controller`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `machine_controller`
- Affected products (2): industrial/automation, industrial/conveyor
- Affected boards: renode-cortex-a53
- Affected configurations (2): industrial/automation@renode-cortex-a53, industrial/conveyor@renode-cortex-a53
- Direct dependencies: actuator_manager, sensor_hub
- Transitive dependencies: service_supervision
- Requires first: `True` (missing_evidence:missing_boot_evidence:actuator_manager, missing_evidence:missing_boot_evidence:sensor_hub, missing_evidence:missing_boot_evidence:service_supervision)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, boot_marker: CONVEYOR: RUNNING, source: experience/apps/machine_controller
- Reason examples:
  - machine_controller: is not shown at work by any boot test on renode-cortex-a53 with MMU_LITE and the static runtime (required by the pack)

### `missing_evidence:missing_boot_evidence:memory_protection`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `memory_protection`
- Affected products (10): ai_compute/node, automotive/gateway, energy/monitoring, industrial/automation, industrial/conveyor, industrial/monitor, mobile/smartphone_arm64, mobile/smartphone_riscv64, mobile/smartphone_x86_64, semiconductor/validation
- Affected boards: hifive1_rev_b, qemu-virt-arm64, qemu-virt-riscv32, qemu-virt-x86_64, renode-cortex-a53, virt
- Affected configurations (12): ai_compute/node@qemu-virt-x86_64, automotive/gateway@renode-cortex-a53, energy/monitoring@hifive1_rev_b, energy/monitoring@qemu-virt-riscv32, industrial/automation@renode-cortex-a53, industrial/conveyor@renode-cortex-a53, industrial/monitor@renode-cortex-a53, mobile/smartphone_arm64@qemu-virt-arm64, mobile/smartphone_arm64@renode-cortex-a53, mobile/smartphone_riscv64@virt, mobile/smartphone_x86_64@qemu-virt-x86_64, semiconductor/validation@qemu-virt-x86_64
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: CI QEMU boot contract targets: arm64_desktop_headless, arm64_desktop_headless_linux, arm64_desktop_smp_headless, arm64_industrial_conveyor_headless, arm64_industrial_monitor_headless (+6 more), board_qualification: CI QEMU boot contract targets: riscv32_edge_headless, riscv32_mmu_lite_headless, riscv32_mmu_lite_smp_headless, board_qualification: CI QEMU boot contract targets: riscv32_rtos_mpu_2p5m_headless, riscv32_rtos_mpu_3m_headless, riscv32_rtos_mpu_headless, riscv32_rtos_mpu_small_headless, riscv32_rtos_mpu_smp_fault_headless (+8 more), board_qualification: CI QEMU boot contract targets: x86_64_desktop_gui, x86_64_desktop_headless, x86_64_desktop_headless_linux, x86_64_desktop_smp_fault_headless, x86_64_desktop_smp_headless (+3 more), boot_marker: RT_PROGRAMS: ISOLATED, source: core/hal/common, source: core/kernel/src/mm
- Reason examples:
  - memory_protection: is not shown at work by any boot test on hifive1_rev_b with MPU_ONLY and the static runtime (required by the pack)
  - memory_protection: is not shown at work by any boot test on qemu-virt-arm64 with MMU_FULL and the full runtime (security, in every image)
  - memory_protection: is not shown at work by any boot test on qemu-virt-riscv32 with MPU_ONLY and the static runtime (required by the pack)
  - memory_protection: is not shown at work by any boot test on qemu-virt-x86_64 with MMU_FULL and the full runtime (required by the pack)
  - memory_protection: is not shown at work by any boot test on qemu-virt-x86_64 with MMU_FULL and the full runtime (security, in every image)
  - memory_protection: is not shown at work by any boot test on renode-cortex-a53 with MMU_FULL and the full runtime (security, in every image)
  - memory_protection: is not shown at work by any boot test on renode-cortex-a53 with MMU_LITE and the static runtime (required by the pack)
  - memory_protection: is not shown at work by any boot test on virt with MMU_FULL and the full runtime (security, in every image)

### `missing_evidence:missing_boot_evidence:monotonic_time`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `monotonic_time`
- Affected products (5): energy/monitoring, industrial/automation, industrial/conveyor, industrial/monitor, mobile/smartphone_arm64
- Affected boards: hifive1_rev_b, qemu-virt-riscv32, renode-cortex-a53
- Affected configurations (6): energy/monitoring@hifive1_rev_b, energy/monitoring@qemu-virt-riscv32, industrial/automation@renode-cortex-a53, industrial/conveyor@renode-cortex-a53, industrial/monitor@renode-cortex-a53, mobile/smartphone_arm64@renode-cortex-a53
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: CI QEMU boot contract targets: riscv32_edge_headless, riscv32_mmu_lite_headless, riscv32_mmu_lite_smp_headless, boot_marker: RT_PROGRAMS: RESTARTED, boot_marker: USER_INIT: SLEEP_WAKE_OK, source: core/kernel/src/time
- Reason examples:
  - monotonic_time: is not shown at work by any boot test on hifive1_rev_b with MPU_ONLY and the static runtime (required by the pack)
  - monotonic_time: is not shown at work by any boot test on qemu-virt-riscv32 with MPU_ONLY and the static runtime (required by the pack)
  - monotonic_time: is not shown at work by any boot test on renode-cortex-a53 with MMU_FULL and the full runtime (required by the pack)
  - monotonic_time: is not shown at work by any boot test on renode-cortex-a53 with MMU_LITE and the static runtime (required by the pack)

### `missing_evidence:missing_boot_evidence:namesvc`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `namesvc`
- Affected products (1): mobile/smartphone_arm64
- Affected boards: renode-cortex-a53
- Affected configurations (1): mobile/smartphone_arm64@renode-cortex-a53
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, boot_marker: NAMESVC_READY, source: core/services/namesvc
- Reason examples:
  - namesvc: is not shown at work by any boot test on renode-cortex-a53 with MMU_FULL and the full runtime (required by the pack)

### `missing_evidence:missing_boot_evidence:nvme`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `nvme`
- Affected products (1): ai_compute/node
- Affected boards: qemu-virt-x86_64
- Affected configurations (1): ai_compute/node@qemu-virt-x86_64
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: CI QEMU boot contract targets: x86_64_desktop_gui, x86_64_desktop_headless, x86_64_desktop_headless_linux, x86_64_desktop_smp_fault_headless, x86_64_desktop_smp_headless (+3 more), source: core/drivers/storage/nvme
- Reason examples:
  - nvme: is not shown at work by any boot test on qemu-virt-x86_64 with MMU_FULL and the full runtime (required by the pack)

### `missing_evidence:missing_boot_evidence:per_core_scheduler`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `per_core_scheduler`
- Affected products (1): mobile/smartphone_arm64
- Affected boards: renode-cortex-a53
- Affected configurations (1): mobile/smartphone_arm64@renode-cortex-a53
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, boot_marker: RT_PROGRAMS: RUNNING, boot_marker: USER_INIT: THREADS_OK, source: core/kernel/src/sched
- Reason examples:
  - per_core_scheduler: is not shown at work by any boot test on renode-cortex-a53 with MMU_FULL and the full runtime (required by the pack)

### `missing_evidence:missing_boot_evidence:privilege_checks`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `privilege_checks`
- Affected products (10): ai_compute/node, automotive/gateway, energy/monitoring, industrial/automation, industrial/conveyor, industrial/monitor, mobile/smartphone_arm64, mobile/smartphone_riscv64, mobile/smartphone_x86_64, semiconductor/validation
- Affected boards: hifive1_rev_b, qemu-virt-arm64, qemu-virt-riscv32, qemu-virt-x86_64, renode-cortex-a53, virt
- Affected configurations (12): ai_compute/node@qemu-virt-x86_64, automotive/gateway@renode-cortex-a53, energy/monitoring@hifive1_rev_b, energy/monitoring@qemu-virt-riscv32, industrial/automation@renode-cortex-a53, industrial/conveyor@renode-cortex-a53, industrial/monitor@renode-cortex-a53, mobile/smartphone_arm64@qemu-virt-arm64, mobile/smartphone_arm64@renode-cortex-a53, mobile/smartphone_riscv64@virt, mobile/smartphone_x86_64@qemu-virt-x86_64, semiconductor/validation@qemu-virt-x86_64
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: CI QEMU boot contract targets: arm64_desktop_headless, arm64_desktop_headless_linux, arm64_desktop_smp_headless, arm64_industrial_conveyor_headless, arm64_industrial_monitor_headless (+6 more), board_qualification: CI QEMU boot contract targets: riscv32_edge_headless, riscv32_mmu_lite_headless, riscv32_mmu_lite_smp_headless, board_qualification: CI QEMU boot contract targets: riscv32_rtos_mpu_2p5m_headless, riscv32_rtos_mpu_3m_headless, riscv32_rtos_mpu_headless, riscv32_rtos_mpu_small_headless, riscv32_rtos_mpu_smp_fault_headless (+8 more), board_qualification: CI QEMU boot contract targets: x86_64_desktop_gui, x86_64_desktop_headless, x86_64_desktop_headless_linux, x86_64_desktop_smp_fault_headless, x86_64_desktop_smp_headless (+3 more), boot_marker: RT_PROGRAMS: ISOLATED, source: core/kernel/src/trap
- Reason examples:
  - privilege_checks: is not shown at work by any boot test on hifive1_rev_b with MPU_ONLY and the static runtime (required by the pack)
  - privilege_checks: is not shown at work by any boot test on qemu-virt-arm64 with MMU_FULL and the full runtime (security, in every image)
  - privilege_checks: is not shown at work by any boot test on qemu-virt-riscv32 with MPU_ONLY and the static runtime (required by the pack)
  - privilege_checks: is not shown at work by any boot test on qemu-virt-x86_64 with MMU_FULL and the full runtime (required by the pack)
  - privilege_checks: is not shown at work by any boot test on qemu-virt-x86_64 with MMU_FULL and the full runtime (security, in every image)
  - privilege_checks: is not shown at work by any boot test on renode-cortex-a53 with MMU_FULL and the full runtime (security, in every image)
  - privilege_checks: is not shown at work by any boot test on renode-cortex-a53 with MMU_LITE and the static runtime (required by the pack)
  - privilege_checks: is not shown at work by any boot test on virt with MMU_FULL and the full runtime (security, in every image)

### `missing_evidence:missing_boot_evidence:process_manager`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `process_manager`
- Affected products (1): mobile/smartphone_arm64
- Affected boards: renode-cortex-a53
- Affected configurations (1): mobile/smartphone_arm64@renode-cortex-a53
- Direct dependencies: namesvc
- Transitive dependencies: none
- Requires first: `True` (missing_evidence:missing_boot_evidence:namesvc)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, boot_marker: PROCESS_MANAGER_READY, source: core/services/process_manager
- Reason examples:
  - process_manager: is not shown at work by any boot test on renode-cortex-a53 with MMU_FULL and the full runtime (required by the pack)

### `missing_evidence:missing_boot_evidence:program_limits`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `program_limits`
- Affected products (3): industrial/conveyor, industrial/monitor, mobile/smartphone_arm64
- Affected boards: renode-cortex-a53
- Affected configurations (3): industrial/conveyor@renode-cortex-a53, industrial/monitor@renode-cortex-a53, mobile/smartphone_arm64@renode-cortex-a53
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, boot_marker: RT_PROGRAMS: MEMORY_LIMIT, boot_marker: USER_INIT: MEMORY_LIMIT_OK, source: core/kernel/src/mm/mem_account.c
- Reason examples:
  - program_limits: is not shown at work by any boot test on renode-cortex-a53 with MMU_FULL and the full runtime (required by the pack)
  - program_limits: is not shown at work by any boot test on renode-cortex-a53 with MMU_LITE and the static runtime (required by the pack)

### `missing_evidence:missing_boot_evidence:program_restart`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `program_restart`
- Affected products (5): automotive/gateway, energy/monitoring, industrial/automation, industrial/conveyor, industrial/monitor
- Affected boards: hifive1_rev_b, qemu-virt-riscv32, renode-cortex-a53
- Affected configurations (6): automotive/gateway@renode-cortex-a53, energy/monitoring@hifive1_rev_b, energy/monitoring@qemu-virt-riscv32, industrial/automation@renode-cortex-a53, industrial/conveyor@renode-cortex-a53, industrial/monitor@renode-cortex-a53
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: CI QEMU boot contract targets: riscv32_edge_headless, riscv32_mmu_lite_headless, riscv32_mmu_lite_smp_headless, boot_marker: RT_PROGRAMS: RESTARTED, source: core/kernel/src/init/bootstrap_launch.c
- Reason examples:
  - program_restart: is not shown at work by any boot test on hifive1_rev_b with MPU_ONLY and the static runtime (required by the pack)
  - program_restart: is not shown at work by any boot test on qemu-virt-riscv32 with MPU_ONLY and the static runtime (required by the pack)
  - program_restart: is not shown at work by any boot test on renode-cortex-a53 with MMU_LITE and the static runtime (required by the pack)

### `missing_evidence:missing_boot_evidence:program_threads`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `program_threads`
- Affected products (1): mobile/smartphone_arm64
- Affected boards: renode-cortex-a53
- Affected configurations (1): mobile/smartphone_arm64@renode-cortex-a53
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, boot_marker: RT_PROGRAMS: THREADS, boot_marker: USER_INIT: THREADS_OK, source: core/kernel/src/process/user_thread.c
- Reason examples:
  - program_threads: is not shown at work by any boot test on renode-cortex-a53 with MMU_FULL and the full runtime (required by the pack)

### `missing_evidence:missing_boot_evidence:rt_task`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `rt_task`
- Affected products (5): automotive/gateway, energy/monitoring, industrial/automation, industrial/conveyor, industrial/monitor
- Affected boards: hifive1_rev_b, qemu-virt-riscv32, renode-cortex-a53
- Affected configurations (6): automotive/gateway@renode-cortex-a53, energy/monitoring@hifive1_rev_b, energy/monitoring@qemu-virt-riscv32, industrial/automation@renode-cortex-a53, industrial/conveyor@renode-cortex-a53, industrial/monitor@renode-cortex-a53
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: CI QEMU boot contract targets: riscv32_edge_headless, riscv32_mmu_lite_headless, riscv32_mmu_lite_smp_headless, boot_marker: RT_PROGRAMS: RUNNING, source: core/services/core/rt_task
- Reason examples:
  - rt_task: is not shown at work by any boot test on hifive1_rev_b with MPU_ONLY and the static runtime (required by the pack)
  - rt_task: is not shown at work by any boot test on qemu-virt-riscv32 with MPU_ONLY and the static runtime (required by the pack)
  - rt_task: is not shown at work by any boot test on renode-cortex-a53 with MMU_LITE and the static runtime (required by the pack)

### `missing_evidence:missing_boot_evidence:sensor_hub`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `sensor_hub`
- Affected products (3): agriculture/gateway, industrial/automation, industrial/conveyor
- Affected boards: renode-cortex-a53, virt
- Affected configurations (3): agriculture/gateway@virt, industrial/automation@renode-cortex-a53, industrial/conveyor@renode-cortex-a53
- Direct dependencies: service_supervision
- Transitive dependencies: none
- Requires first: `True` (missing_evidence:missing_boot_evidence:service_supervision)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, board_qualification: CI QEMU boot contract targets: riscv32_rtos_mpu_2p5m_headless, riscv32_rtos_mpu_3m_headless, riscv32_rtos_mpu_headless, riscv32_rtos_mpu_small_headless, riscv32_rtos_mpu_smp_fault_headless (+8 more), boot_marker: CONVEYOR: SENSOR_HUB_ENDS, drive off after, source: core/services/sensor_hub
- Reason examples:
  - sensor_hub: is not shown at work by any boot test on renode-cortex-a53 with MMU_LITE and the static runtime (required by the pack)
  - sensor_hub: is not shown at work by any boot test on virt with MMU_LITE and the static runtime (required by the pack)

### `missing_evidence:missing_boot_evidence:serial_ns16550`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `serial_ns16550`
- Affected products (1): energy/monitoring
- Affected boards: hifive1_rev_b, qemu-virt-riscv32
- Affected configurations (2): energy/monitoring@hifive1_rev_b, energy/monitoring@qemu-virt-riscv32
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: CI QEMU boot contract targets: riscv32_edge_headless, riscv32_mmu_lite_headless, riscv32_mmu_lite_smp_headless, boot_marker: BOOT_HANDOFF: VALIDATED, source: core/drivers/serial/ns16550
- Reason examples:
  - serial_ns16550: is not shown at work by any boot test on hifive1_rev_b with MPU_ONLY and the static runtime (required by the pack)
  - serial_ns16550: is not shown at work by any boot test on qemu-virt-riscv32 with MPU_ONLY and the static runtime (required by the pack)

### `missing_evidence:missing_boot_evidence:serial_pl011`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `serial_pl011`
- Affected products (4): industrial/automation, industrial/conveyor, industrial/monitor, mobile/smartphone_arm64
- Affected boards: renode-cortex-a53
- Affected configurations (4): industrial/automation@renode-cortex-a53, industrial/conveyor@renode-cortex-a53, industrial/monitor@renode-cortex-a53, mobile/smartphone_arm64@renode-cortex-a53
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, boot_marker: BOOT_HANDOFF: VALIDATED, source: core/drivers/serial/pl011
- Reason examples:
  - serial_pl011: is not shown at work by any boot test on renode-cortex-a53 with MMU_FULL and the full runtime (required by the pack)
  - serial_pl011: is not shown at work by any boot test on renode-cortex-a53 with MMU_LITE and the static runtime (required by the pack)

### `missing_evidence:missing_boot_evidence:serial_sifive`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `serial_sifive`
- Affected products (1): energy/monitoring
- Affected boards: hifive1_rev_b, qemu-virt-riscv32
- Affected configurations (2): energy/monitoring@hifive1_rev_b, energy/monitoring@qemu-virt-riscv32
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: CI QEMU boot contract targets: riscv32_edge_headless, riscv32_mmu_lite_headless, riscv32_mmu_lite_smp_headless, boot_marker: BOOT_HANDOFF: VALIDATED, source: core/drivers/serial/sifive_uart
- Reason examples:
  - serial_sifive: is not shown at work by any boot test on hifive1_rev_b with MPU_ONLY and the static runtime (the build adds it for hifive1_rev_b)
  - serial_sifive: is not shown at work by any boot test on qemu-virt-riscv32 with MPU_ONLY and the static runtime (the build adds it for qemu-virt-riscv32)

### `missing_evidence:missing_boot_evidence:service_supervision`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `service_supervision`
- Affected products (3): agriculture/gateway, industrial/automation, industrial/conveyor
- Affected boards: renode-cortex-a53, virt
- Affected configurations (3): agriculture/gateway@virt, industrial/automation@renode-cortex-a53, industrial/conveyor@renode-cortex-a53
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, board_qualification: CI QEMU boot contract targets: riscv32_rtos_mpu_2p5m_headless, riscv32_rtos_mpu_3m_headless, riscv32_rtos_mpu_headless, riscv32_rtos_mpu_small_headless, riscv32_rtos_mpu_smp_fault_headless (+8 more), boot_marker: RT_SUPERVISION: WORKS, source: core/lib/supervision, source: core/services/core/rt-supervisor/rt_services.c
- Reason examples:
  - service_supervision: is not shown at work by any boot test on renode-cortex-a53 with MMU_LITE and the static runtime (required by sensor_hub)
  - service_supervision: is not shown at work by any boot test on renode-cortex-a53 with MMU_LITE and the static runtime (required by the pack)
  - service_supervision: is not shown at work by any boot test on virt with MMU_LITE and the static runtime (required by sensor_hub)

### `missing_evidence:missing_boot_evidence:shared_memory`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `shared_memory`
- Affected products (1): mobile/smartphone_arm64
- Affected boards: renode-cortex-a53
- Affected configurations (1): mobile/smartphone_arm64@renode-cortex-a53
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, boot_marker: RT_PROGRAMS: SHARED_MEMORY, boot_marker: USER_INIT: SHARED_MEMORY_OK, source: core/kernel/src/mm/vm/memory_object.c
- Reason examples:
  - shared_memory: is not shown at work by any boot test on renode-cortex-a53 with MMU_FULL and the full runtime (required by the pack)

### `missing_evidence:missing_boot_evidence:virt_can`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `virt_can`
- Affected products (1): automotive/gateway
- Affected boards: qemu-virt-arm64, renode-cortex-a53
- Affected configurations (2): automotive/gateway@qemu-virt-arm64, automotive/gateway@renode-cortex-a53
- Direct dependencies: can_core
- Transitive dependencies: none
- Requires first: `True` (missing_evidence:missing_boot_evidence:can_core)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, board_qualification: CI QEMU boot contract targets: arm64_desktop_headless, arm64_desktop_headless_linux, arm64_desktop_smp_headless, arm64_industrial_conveyor_headless, arm64_industrial_monitor_headless (+6 more), source: core/drivers/devices/virt_can
- Reason examples:
  - virt_can: is not shown at work by any boot test on qemu-virt-arm64 with MMU_LITE and the static runtime (required by the pack)
  - virt_can: is not shown at work by any boot test on renode-cortex-a53 with MMU_LITE and the static runtime (required by the pack)

### `missing_evidence:missing_boot_evidence:virtio_net`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `virtio_net`
- Affected products (3): agriculture/gateway, ai_compute/node, semiconductor/validation
- Affected boards: qemu-virt-x86_64, virt
- Affected configurations (3): agriculture/gateway@virt, ai_compute/node@qemu-virt-x86_64, semiconductor/validation@qemu-virt-x86_64
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: CI QEMU boot contract targets: riscv32_rtos_mpu_2p5m_headless, riscv32_rtos_mpu_3m_headless, riscv32_rtos_mpu_headless, riscv32_rtos_mpu_small_headless, riscv32_rtos_mpu_smp_fault_headless (+8 more), board_qualification: CI QEMU boot contract targets: x86_64_desktop_gui, x86_64_desktop_headless, x86_64_desktop_headless_linux, x86_64_desktop_smp_fault_headless, x86_64_desktop_smp_headless (+3 more), source: core/drivers/net/virtio_net
- Reason examples:
  - virtio_net: is not shown at work by any boot test on qemu-virt-x86_64 with MMU_FULL and the full runtime (required by the pack)
  - virtio_net: is not shown at work by any boot test on virt with MMU_LITE and the static runtime (required by the pack)

### `missing_evidence:missing_boot_evidence:vm_manager`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `vm_manager`
- Affected products (1): mobile/smartphone_arm64
- Affected boards: renode-cortex-a53
- Affected configurations (1): mobile/smartphone_arm64@renode-cortex-a53
- Direct dependencies: namesvc, process_manager
- Transitive dependencies: none
- Requires first: `True` (missing_evidence:missing_boot_evidence:namesvc, missing_evidence:missing_boot_evidence:process_manager)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, boot_marker: VM_MANAGER_READY, source: core/services/vm_manager
- Reason examples:
  - vm_manager: is not shown at work by any boot test on renode-cortex-a53 with MMU_FULL and the full runtime (required by the pack)

### `missing_evidence:missing_boot_evidence:vm_test_client`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `vm_test_client`
- Affected products (1): mobile/smartphone_arm64
- Affected boards: renode-cortex-a53
- Affected configurations (1): mobile/smartphone_arm64@renode-cortex-a53
- Direct dependencies: namesvc
- Transitive dependencies: none
- Requires first: `True` (missing_evidence:missing_boot_evidence:namesvc)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, boot_marker: USER_INIT: SHARED_MEMORY_OK, source: core/services/core/vm_test_client
- Reason examples:
  - vm_test_client: is not shown at work by any boot test on renode-cortex-a53 with MMU_FULL and the full runtime (the build adds it with namesvc)

### `missing_evidence:missing_boot_evidence:watchdog`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `watchdog`
- Affected products (5): agriculture/gateway, automotive/gateway, energy/monitoring, industrial/automation, industrial/conveyor
- Affected boards: hifive1_rev_b, qemu-virt-riscv32, renode-cortex-a53, virt
- Affected configurations (6): agriculture/gateway@virt, automotive/gateway@renode-cortex-a53, energy/monitoring@hifive1_rev_b, energy/monitoring@qemu-virt-riscv32, industrial/automation@renode-cortex-a53, industrial/conveyor@renode-cortex-a53
- Direct dependencies: watchdog_6300esb
- Transitive dependencies: none
- Requires first: `True` (missing_evidence:missing_boot_evidence:watchdog_6300esb, unsupported_hardware:hardware_capability:watchdog)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: CI QEMU boot contract targets: riscv32_edge_headless, riscv32_mmu_lite_headless, riscv32_mmu_lite_smp_headless, board_qualification: CI QEMU boot contract targets: riscv32_rtos_mpu_2p5m_headless, riscv32_rtos_mpu_3m_headless, riscv32_rtos_mpu_headless, riscv32_rtos_mpu_small_headless, riscv32_rtos_mpu_smp_fault_headless (+8 more), boot_marker: RT_WATCHDOG: RESTARTED_THE_MACHINE, source: core/kernel/src/device/watchdog.c
- Reason examples:
  - watchdog: is not shown at work by any boot test on hifive1_rev_b with MPU_ONLY and the static runtime (required by the pack)
  - watchdog: is not shown at work by any boot test on qemu-virt-riscv32 with MPU_ONLY and the static runtime (required by the pack)
  - watchdog: is not shown at work by any boot test on renode-cortex-a53 with MMU_LITE and the static runtime (required by the pack)
  - watchdog: is not shown at work by any boot test on virt with MMU_LITE and the static runtime (required by the pack)

### `missing_evidence:missing_boot_evidence:watchdog_6300esb`

- Kind: `missing_evidence`
- Category: `missing_boot_evidence`
- Component: `watchdog_6300esb`
- Affected products (2): agriculture/gateway, energy/monitoring
- Affected boards: hifive1_rev_b, qemu-virt-riscv32, virt
- Affected configurations (3): agriculture/gateway@virt, energy/monitoring@hifive1_rev_b, energy/monitoring@qemu-virt-riscv32
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: CI QEMU boot contract targets: riscv32_edge_headless, riscv32_mmu_lite_headless, riscv32_mmu_lite_smp_headless, board_qualification: CI QEMU boot contract targets: riscv32_rtos_mpu_2p5m_headless, riscv32_rtos_mpu_3m_headless, riscv32_rtos_mpu_headless, riscv32_rtos_mpu_small_headless, riscv32_rtos_mpu_smp_fault_headless (+8 more), boot_marker: RT_WATCHDOG: RESTARTED_THE_MACHINE, source: core/drivers/watchdog
- Reason examples:
  - watchdog_6300esb: is not shown at work by any boot test on hifive1_rev_b with MPU_ONLY and the static runtime (required by watchdog)
  - watchdog_6300esb: is not shown at work by any boot test on qemu-virt-riscv32 with MPU_ONLY and the static runtime (required by watchdog)
  - watchdog_6300esb: is not shown at work by any boot test on virt with MMU_LITE and the static runtime (required by watchdog)

### `unfinished:missing_component_implementation:energy_logger`

- Kind: `unfinished`
- Category: `missing_component_implementation`
- Component: `energy_logger`
- Affected products (1): energy/monitoring
- Affected boards: hifive1_rev_b, qemu-virt-riscv32, virt
- Affected configurations (3): energy/monitoring@hifive1_rev_b, energy/monitoring@qemu-virt-riscv32, energy/monitoring@virt
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: CI QEMU boot contract targets: riscv32_edge_headless, riscv32_mmu_lite_headless, riscv32_mmu_lite_smp_headless, board_qualification: CI QEMU boot contract targets: riscv32_rtos_mpu_2p5m_headless, riscv32_rtos_mpu_3m_headless, riscv32_rtos_mpu_headless, riscv32_rtos_mpu_small_headless, riscv32_rtos_mpu_smp_fault_headless (+8 more)
- Reason examples:
  - energy_logger: is not written yet (required by the pack)

### `unfinished:missing_component_implementation:field_gateway`

- Kind: `unfinished`
- Category: `missing_component_implementation`
- Component: `field_gateway`
- Affected products (1): agriculture/gateway
- Affected boards: virt
- Affected configurations (1): agriculture/gateway@virt
- Direct dependencies: sensor_hub
- Transitive dependencies: service_supervision
- Requires first: `True` (missing_evidence:missing_boot_evidence:sensor_hub, missing_evidence:missing_boot_evidence:service_supervision)
- Evidence references: board_qualification: CI QEMU boot contract targets: riscv32_rtos_mpu_2p5m_headless, riscv32_rtos_mpu_3m_headless, riscv32_rtos_mpu_headless, riscv32_rtos_mpu_small_headless, riscv32_rtos_mpu_smp_fault_headless (+8 more)
- Reason examples:
  - field_gateway: is not written yet (required by the pack)

### `unfinished:missing_component_implementation:guaranteed_execution_time`

- Kind: `unfinished`
- Category: `missing_component_implementation`
- Component: `guaranteed_execution_time`
- Affected products (1): industrial/automation
- Affected boards: qemu-virt-arm64, renode-cortex-a53
- Affected configurations (2): industrial/automation@qemu-virt-arm64, industrial/automation@renode-cortex-a53
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, board_qualification: CI QEMU boot contract targets: arm64_desktop_headless, arm64_desktop_headless_linux, arm64_desktop_smp_headless, arm64_industrial_conveyor_headless, arm64_industrial_monitor_headless (+6 more)
- Reason examples:
  - guaranteed_execution_time: is not written yet (required by the pack)

### `unfinished:missing_component_implementation:inference_server`

- Kind: `unfinished`
- Category: `missing_component_implementation`
- Component: `inference_server`
- Affected products (1): ai_compute/node
- Affected boards: qemu-virt-x86_64
- Affected configurations (1): ai_compute/node@qemu-virt-x86_64
- Direct dependencies: accelmgr
- Transitive dependencies: namesvc
- Requires first: `True` (missing_evidence:missing_boot_evidence:accelmgr, missing_evidence:missing_boot_evidence:namesvc)
- Evidence references: board_qualification: CI QEMU boot contract targets: x86_64_desktop_gui, x86_64_desktop_headless, x86_64_desktop_headless_linux, x86_64_desktop_smp_fault_headless, x86_64_desktop_smp_headless (+3 more)
- Reason examples:
  - inference_server: is not written yet (required by the pack)

### `unfinished:missing_component_implementation:instrument_sequencer`

- Kind: `unfinished`
- Category: `missing_component_implementation`
- Component: `instrument_sequencer`
- Affected products (1): semiconductor/validation
- Affected boards: qemu-virt-x86_64
- Affected configurations (1): semiconductor/validation@qemu-virt-x86_64
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: CI QEMU boot contract targets: x86_64_desktop_gui, x86_64_desktop_headless, x86_64_desktop_headless_linux, x86_64_desktop_smp_fault_headless, x86_64_desktop_smp_headless (+3 more)
- Reason examples:
  - instrument_sequencer: is not written yet (required by the pack)

### `unfinished:missing_component_implementation:modbus`

- Kind: `unfinished`
- Category: `missing_component_implementation`
- Component: `modbus`
- Affected products (2): energy/monitoring, industrial/automation
- Affected boards: hifive1_rev_b, qemu-virt-arm64, qemu-virt-riscv32, renode-cortex-a53, virt
- Affected configurations (5): energy/monitoring@hifive1_rev_b, energy/monitoring@qemu-virt-riscv32, energy/monitoring@virt, industrial/automation@qemu-virt-arm64, industrial/automation@renode-cortex-a53
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: CI QEMU boot contract targets: arm64_desktop_headless, arm64_desktop_headless_linux, arm64_desktop_smp_headless, arm64_industrial_conveyor_headless, arm64_industrial_monitor_headless (+6 more), board_qualification: CI QEMU boot contract targets: riscv32_edge_headless, riscv32_mmu_lite_headless, riscv32_mmu_lite_smp_headless, board_qualification: CI QEMU boot contract targets: riscv32_rtos_mpu_2p5m_headless, riscv32_rtos_mpu_3m_headless, riscv32_rtos_mpu_headless, riscv32_rtos_mpu_small_headless, riscv32_rtos_mpu_smp_fault_headless (+8 more)
- Reason examples:
  - modbus: is not written yet (required by the pack)

### `unfinished:missing_component_implementation:mqtt`

- Kind: `unfinished`
- Category: `missing_component_implementation`
- Component: `mqtt`
- Affected products (1): agriculture/gateway
- Affected boards: virt
- Affected configurations (1): agriculture/gateway@virt
- Direct dependencies: network_stack
- Transitive dependencies: none
- Requires first: `True` (unfinished:missing_service_integration:network_stack)
- Evidence references: board_qualification: CI QEMU boot contract targets: riscv32_rtos_mpu_2p5m_headless, riscv32_rtos_mpu_3m_headless, riscv32_rtos_mpu_headless, riscv32_rtos_mpu_small_headless, riscv32_rtos_mpu_smp_fault_headless (+8 more)
- Reason examples:
  - mqtt: is not written yet (required by the pack)

### `unfinished:missing_component_implementation:scpi`

- Kind: `unfinished`
- Category: `missing_component_implementation`
- Component: `scpi`
- Affected products (1): semiconductor/validation
- Affected boards: qemu-virt-x86_64
- Affected configurations (1): semiconductor/validation@qemu-virt-x86_64
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: CI QEMU boot contract targets: x86_64_desktop_gui, x86_64_desktop_headless, x86_64_desktop_headless_linux, x86_64_desktop_smp_fault_headless, x86_64_desktop_smp_headless (+3 more)
- Reason examples:
  - scpi: is not written yet (required by the pack)

### `unfinished:missing_component_implementation:trusted_boot`

- Kind: `unfinished`
- Category: `missing_component_implementation`
- Component: `trusted_boot`
- Affected products (1): automotive/gateway
- Affected boards: qemu-virt-arm64, renode-cortex-a53
- Affected configurations (2): automotive/gateway@qemu-virt-arm64, automotive/gateway@renode-cortex-a53
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, board_qualification: CI QEMU boot contract targets: arm64_desktop_headless, arm64_desktop_headless_linux, arm64_desktop_smp_headless, arm64_industrial_conveyor_headless, arm64_industrial_monitor_headless (+6 more)
- Reason examples:
  - trusted_boot: is not written yet (required by the pack)

### `unfinished:missing_component_implementation:uds`

- Kind: `unfinished`
- Category: `missing_component_implementation`
- Component: `uds`
- Affected products (1): automotive/gateway
- Affected boards: qemu-virt-arm64, renode-cortex-a53
- Affected configurations (2): automotive/gateway@qemu-virt-arm64, automotive/gateway@renode-cortex-a53
- Direct dependencies: can_manager
- Transitive dependencies: can_core
- Requires first: `True` (missing_evidence:missing_boot_evidence:can_core, unfinished:missing_service_integration:can_manager)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, board_qualification: CI QEMU boot contract targets: arm64_desktop_headless, arm64_desktop_headless_linux, arm64_desktop_smp_headless, arm64_industrial_conveyor_headless, arm64_industrial_monitor_headless (+6 more)
- Reason examples:
  - uds: is not written yet (required by the pack)

### `unfinished:missing_component_implementation:vehicle_gateway`

- Kind: `unfinished`
- Category: `missing_component_implementation`
- Component: `vehicle_gateway`
- Affected products (1): automotive/gateway
- Affected boards: qemu-virt-arm64, renode-cortex-a53
- Affected configurations (2): automotive/gateway@qemu-virt-arm64, automotive/gateway@renode-cortex-a53
- Direct dependencies: can_manager
- Transitive dependencies: can_core
- Requires first: `True` (missing_evidence:missing_boot_evidence:can_core, unfinished:missing_service_integration:can_manager)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, board_qualification: CI QEMU boot contract targets: arm64_desktop_headless, arm64_desktop_headless_linux, arm64_desktop_smp_headless, arm64_industrial_conveyor_headless, arm64_industrial_monitor_headless (+6 more)
- Reason examples:
  - vehicle_gateway: is not written yet (required by the pack)

### `unfinished:missing_service_integration:can_manager`

- Kind: `unfinished`
- Category: `missing_service_integration`
- Component: `can_manager`
- Affected products (1): automotive/gateway
- Affected boards: qemu-virt-arm64, renode-cortex-a53
- Affected configurations (2): automotive/gateway@qemu-virt-arm64, automotive/gateway@renode-cortex-a53
- Direct dependencies: can_core
- Transitive dependencies: none
- Requires first: `True` (missing_evidence:missing_boot_evidence:can_core)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, board_qualification: CI QEMU boot contract targets: arm64_desktop_headless, arm64_desktop_headless_linux, arm64_desktop_smp_headless, arm64_industrial_conveyor_headless, arm64_industrial_monitor_headless (+6 more), source: core/services/can/canmgr
- Reason examples:
  - can_manager: cannot be put into an image yet (it is not in the services catalog) (required by the pack)

### `unfinished:missing_service_integration:network_stack`

- Kind: `unfinished`
- Category: `missing_service_integration`
- Component: `network_stack`
- Affected products (1): agriculture/gateway
- Affected boards: virt
- Affected configurations (1): agriculture/gateway@virt
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: CI QEMU boot contract targets: riscv32_rtos_mpu_2p5m_headless, riscv32_rtos_mpu_3m_headless, riscv32_rtos_mpu_headless, riscv32_rtos_mpu_small_headless, riscv32_rtos_mpu_smp_fault_headless (+8 more), source: core/services/netstack
- Reason examples:
  - network_stack: cannot be put into an image yet (it is not in the services catalog) (required by the pack)

### `unsupported_hardware:architecture_incompatible:arm64`

- Kind: `unsupported_hardware`
- Category: `architecture_incompatible`
- Component: `None`
- Affected products (5): automotive/gateway, industrial/automation, industrial/conveyor, industrial/monitor, mobile/smartphone_arm64
- Affected boards: hifive1_rev_b, mps3-an536, qemu-virt-arm32, qemu-virt-riscv32, qemu-virt-x86_64, stm32f407_discovery, virt
- Affected configurations (35): automotive/gateway@hifive1_rev_b, automotive/gateway@mps3-an536, automotive/gateway@qemu-virt-arm32, automotive/gateway@qemu-virt-riscv32, automotive/gateway@qemu-virt-x86_64, automotive/gateway@stm32f407_discovery, automotive/gateway@virt, industrial/automation@hifive1_rev_b, industrial/automation@mps3-an536, industrial/automation@qemu-virt-arm32, industrial/automation@qemu-virt-riscv32, industrial/automation@qemu-virt-x86_64, industrial/automation@stm32f407_discovery, industrial/automation@virt, industrial/conveyor@hifive1_rev_b, industrial/conveyor@mps3-an536, industrial/conveyor@qemu-virt-arm32, industrial/conveyor@qemu-virt-riscv32, industrial/conveyor@qemu-virt-x86_64, industrial/conveyor@stm32f407_discovery, industrial/conveyor@virt, industrial/monitor@hifive1_rev_b, industrial/monitor@mps3-an536, industrial/monitor@qemu-virt-arm32, industrial/monitor@qemu-virt-riscv32, industrial/monitor@qemu-virt-x86_64, industrial/monitor@stm32f407_discovery, industrial/monitor@virt, mobile/smartphone_arm64@hifive1_rev_b, mobile/smartphone_arm64@mps3-an536, mobile/smartphone_arm64@qemu-virt-arm32, mobile/smartphone_arm64@qemu-virt-riscv32, mobile/smartphone_arm64@qemu-virt-x86_64, mobile/smartphone_arm64@stm32f407_discovery, mobile/smartphone_arm64@virt
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: Board manifest validated (platform/boards/stm32f407_discovery/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: CI QEMU boot contract targets: arm32_edge_headless, arm32_edge_headless_linux, arm32_mmu_lite_headless, arm32_mmu_lite_smp_headless, board_qualification: CI QEMU boot contract targets: arm32_rtos_mpu_headless, arm32_rtos_mpu_smp_headless, board_qualification: CI QEMU boot contract targets: riscv32_edge_headless, riscv32_mmu_lite_headless, riscv32_mmu_lite_smp_headless, board_qualification: CI QEMU boot contract targets: riscv32_rtos_mpu_2p5m_headless, riscv32_rtos_mpu_3m_headless, riscv32_rtos_mpu_headless, riscv32_rtos_mpu_small_headless, riscv32_rtos_mpu_smp_fault_headless (+8 more), board_qualification: CI QEMU boot contract targets: x86_64_desktop_gui, x86_64_desktop_headless, x86_64_desktop_headless_linux, x86_64_desktop_smp_fault_headless, x86_64_desktop_smp_headless (+3 more)
- Reason examples:
  - board hifive1_rev_b supports riscv32, not arm64
  - board mps3-an536 supports arm32, not arm64
  - board qemu-virt-arm32 supports arm32, not arm64
  - board qemu-virt-riscv32 supports riscv32, not arm64
  - board qemu-virt-x86_64 supports x86_64, not arm64
  - board stm32f407_discovery supports arm32, not arm64
  - board virt supports riscv32, riscv64, not arm64
  - target: the board hifive1_rev_b is not arm64
  - target: the board mps3-an536 is not arm64
  - target: the board qemu-virt-arm32 is not arm64
  - target: the board qemu-virt-riscv32 is not arm64
  - target: the board qemu-virt-x86_64 is not arm64
  - target: the board stm32f407_discovery is not arm64
  - target: the board virt is not arm64

### `unsupported_hardware:architecture_incompatible:riscv32`

- Kind: `unsupported_hardware`
- Category: `architecture_incompatible`
- Component: `None`
- Affected products (1): energy/monitoring
- Affected boards: mps3-an536, qemu-virt-arm32, qemu-virt-arm64, qemu-virt-x86_64, renode-cortex-a53, stm32f407_discovery
- Affected configurations (6): energy/monitoring@mps3-an536, energy/monitoring@qemu-virt-arm32, energy/monitoring@qemu-virt-arm64, energy/monitoring@qemu-virt-x86_64, energy/monitoring@renode-cortex-a53, energy/monitoring@stm32f407_discovery
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, board_qualification: Board manifest validated (platform/boards/stm32f407_discovery/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: CI QEMU boot contract targets: arm32_edge_headless, arm32_edge_headless_linux, arm32_mmu_lite_headless, arm32_mmu_lite_smp_headless, board_qualification: CI QEMU boot contract targets: arm32_rtos_mpu_headless, arm32_rtos_mpu_smp_headless, board_qualification: CI QEMU boot contract targets: arm64_desktop_headless, arm64_desktop_headless_linux, arm64_desktop_smp_headless, arm64_industrial_conveyor_headless, arm64_industrial_monitor_headless (+6 more), board_qualification: CI QEMU boot contract targets: x86_64_desktop_gui, x86_64_desktop_headless, x86_64_desktop_headless_linux, x86_64_desktop_smp_fault_headless, x86_64_desktop_smp_headless (+3 more)
- Reason examples:
  - board mps3-an536 supports arm32, not riscv32
  - board qemu-virt-arm32 supports arm32, not riscv32
  - board qemu-virt-arm64 supports arm64, not riscv32
  - board qemu-virt-x86_64 supports x86_64, not riscv32
  - board renode-cortex-a53 supports arm64, not riscv32
  - board stm32f407_discovery supports arm32, not riscv32
  - target: the board mps3-an536 is not riscv32
  - target: the board qemu-virt-arm32 is not riscv32
  - target: the board qemu-virt-arm64 is not riscv32
  - target: the board qemu-virt-x86_64 is not riscv32
  - target: the board renode-cortex-a53 is not riscv32
  - target: the board stm32f407_discovery is not riscv32

### `unsupported_hardware:architecture_incompatible:riscv64`

- Kind: `unsupported_hardware`
- Category: `architecture_incompatible`
- Component: `None`
- Affected products (2): agriculture/gateway, mobile/smartphone_riscv64
- Affected boards: hifive1_rev_b, mps3-an536, qemu-virt-arm32, qemu-virt-arm64, qemu-virt-riscv32, qemu-virt-x86_64, renode-cortex-a53, stm32f407_discovery
- Affected configurations (16): agriculture/gateway@hifive1_rev_b, agriculture/gateway@mps3-an536, agriculture/gateway@qemu-virt-arm32, agriculture/gateway@qemu-virt-arm64, agriculture/gateway@qemu-virt-riscv32, agriculture/gateway@qemu-virt-x86_64, agriculture/gateway@renode-cortex-a53, agriculture/gateway@stm32f407_discovery, mobile/smartphone_riscv64@hifive1_rev_b, mobile/smartphone_riscv64@mps3-an536, mobile/smartphone_riscv64@qemu-virt-arm32, mobile/smartphone_riscv64@qemu-virt-arm64, mobile/smartphone_riscv64@qemu-virt-riscv32, mobile/smartphone_riscv64@qemu-virt-x86_64, mobile/smartphone_riscv64@renode-cortex-a53, mobile/smartphone_riscv64@stm32f407_discovery
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: Board manifest validated (platform/boards/stm32f407_discovery/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: CI QEMU boot contract targets: arm32_edge_headless, arm32_edge_headless_linux, arm32_mmu_lite_headless, arm32_mmu_lite_smp_headless, board_qualification: CI QEMU boot contract targets: arm32_rtos_mpu_headless, arm32_rtos_mpu_smp_headless, board_qualification: CI QEMU boot contract targets: arm64_desktop_headless, arm64_desktop_headless_linux, arm64_desktop_smp_headless, arm64_industrial_conveyor_headless, arm64_industrial_monitor_headless (+6 more), board_qualification: CI QEMU boot contract targets: riscv32_edge_headless, riscv32_mmu_lite_headless, riscv32_mmu_lite_smp_headless, board_qualification: CI QEMU boot contract targets: x86_64_desktop_gui, x86_64_desktop_headless, x86_64_desktop_headless_linux, x86_64_desktop_smp_fault_headless, x86_64_desktop_smp_headless (+3 more)
- Reason examples:
  - board hifive1_rev_b supports riscv32, not riscv64
  - board mps3-an536 supports arm32, not riscv64
  - board qemu-virt-arm32 supports arm32, not riscv64
  - board qemu-virt-arm64 supports arm64, not riscv64
  - board qemu-virt-riscv32 supports riscv32, not riscv64
  - board qemu-virt-x86_64 supports x86_64, not riscv64
  - board renode-cortex-a53 supports arm64, not riscv64
  - board stm32f407_discovery supports arm32, not riscv64
  - target: the board hifive1_rev_b is not riscv64
  - target: the board mps3-an536 is not riscv64
  - target: the board qemu-virt-arm32 is not riscv64
  - target: the board qemu-virt-arm64 is not riscv64
  - target: the board qemu-virt-riscv32 is not riscv64
  - target: the board qemu-virt-x86_64 is not riscv64
  - target: the board renode-cortex-a53 is not riscv64
  - target: the board stm32f407_discovery is not riscv64

### `unsupported_hardware:architecture_incompatible:x86_64`

- Kind: `unsupported_hardware`
- Category: `architecture_incompatible`
- Component: `None`
- Affected products (3): ai_compute/node, mobile/smartphone_x86_64, semiconductor/validation
- Affected boards: hifive1_rev_b, mps3-an536, qemu-virt-arm32, qemu-virt-arm64, qemu-virt-riscv32, renode-cortex-a53, stm32f407_discovery, virt
- Affected configurations (24): ai_compute/node@hifive1_rev_b, ai_compute/node@mps3-an536, ai_compute/node@qemu-virt-arm32, ai_compute/node@qemu-virt-arm64, ai_compute/node@qemu-virt-riscv32, ai_compute/node@renode-cortex-a53, ai_compute/node@stm32f407_discovery, ai_compute/node@virt, mobile/smartphone_x86_64@hifive1_rev_b, mobile/smartphone_x86_64@mps3-an536, mobile/smartphone_x86_64@qemu-virt-arm32, mobile/smartphone_x86_64@qemu-virt-arm64, mobile/smartphone_x86_64@qemu-virt-riscv32, mobile/smartphone_x86_64@renode-cortex-a53, mobile/smartphone_x86_64@stm32f407_discovery, mobile/smartphone_x86_64@virt, semiconductor/validation@hifive1_rev_b, semiconductor/validation@mps3-an536, semiconductor/validation@qemu-virt-arm32, semiconductor/validation@qemu-virt-arm64, semiconductor/validation@qemu-virt-riscv32, semiconductor/validation@renode-cortex-a53, semiconductor/validation@stm32f407_discovery, semiconductor/validation@virt
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: Board manifest validated (platform/boards/stm32f407_discovery/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: CI QEMU boot contract targets: arm32_edge_headless, arm32_edge_headless_linux, arm32_mmu_lite_headless, arm32_mmu_lite_smp_headless, board_qualification: CI QEMU boot contract targets: arm32_rtos_mpu_headless, arm32_rtos_mpu_smp_headless, board_qualification: CI QEMU boot contract targets: arm64_desktop_headless, arm64_desktop_headless_linux, arm64_desktop_smp_headless, arm64_industrial_conveyor_headless, arm64_industrial_monitor_headless (+6 more), board_qualification: CI QEMU boot contract targets: riscv32_edge_headless, riscv32_mmu_lite_headless, riscv32_mmu_lite_smp_headless, board_qualification: CI QEMU boot contract targets: riscv32_rtos_mpu_2p5m_headless, riscv32_rtos_mpu_3m_headless, riscv32_rtos_mpu_headless, riscv32_rtos_mpu_small_headless, riscv32_rtos_mpu_smp_fault_headless (+8 more)
- Reason examples:
  - board hifive1_rev_b supports riscv32, not x86_64
  - board mps3-an536 supports arm32, not x86_64
  - board qemu-virt-arm32 supports arm32, not x86_64
  - board qemu-virt-arm64 supports arm64, not x86_64
  - board qemu-virt-riscv32 supports riscv32, not x86_64
  - board renode-cortex-a53 supports arm64, not x86_64
  - board stm32f407_discovery supports arm32, not x86_64
  - board virt supports riscv32, riscv64, not x86_64
  - target: the board hifive1_rev_b is not x86_64
  - target: the board mps3-an536 is not x86_64
  - target: the board qemu-virt-arm32 is not x86_64
  - target: the board qemu-virt-arm64 is not x86_64
  - target: the board qemu-virt-riscv32 is not x86_64
  - target: the board renode-cortex-a53 is not x86_64
  - target: the board stm32f407_discovery is not x86_64
  - target: the board virt is not x86_64

### `unsupported_hardware:cpu_count_limit:requires:2`

- Kind: `unsupported_hardware`
- Category: `cpu_count_limit`
- Component: `None`
- Affected products (1): mobile/smartphone_x86_64
- Affected boards: hifive1_rev_b, renode-cortex-a53, stm32f407_discovery
- Affected configurations (3): mobile/smartphone_x86_64@hifive1_rev_b, mobile/smartphone_x86_64@renode-cortex-a53, mobile/smartphone_x86_64@stm32f407_discovery
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: Board manifest validated (platform/boards/stm32f407_discovery/board.yaml); not yet verified on emulator/hardware in CI
- Reason examples:
  - board hifive1_rev_b provides up to 1 CPU(s), pack requires 2
  - board renode-cortex-a53 provides up to 1 CPU(s), pack requires 2
  - board stm32f407_discovery provides up to 1 CPU(s), pack requires 2

### `unsupported_hardware:cpu_count_limit:requires:4`

- Kind: `unsupported_hardware`
- Category: `cpu_count_limit`
- Component: `None`
- Affected products (7): agriculture/gateway, ai_compute/node, automotive/gateway, industrial/automation, mobile/smartphone_arm64, mobile/smartphone_riscv64, semiconductor/validation
- Affected boards: hifive1_rev_b, mps3-an536, renode-cortex-a53, stm32f407_discovery
- Affected configurations (28): agriculture/gateway@hifive1_rev_b, agriculture/gateway@mps3-an536, agriculture/gateway@renode-cortex-a53, agriculture/gateway@stm32f407_discovery, ai_compute/node@hifive1_rev_b, ai_compute/node@mps3-an536, ai_compute/node@renode-cortex-a53, ai_compute/node@stm32f407_discovery, automotive/gateway@hifive1_rev_b, automotive/gateway@mps3-an536, automotive/gateway@renode-cortex-a53, automotive/gateway@stm32f407_discovery, industrial/automation@hifive1_rev_b, industrial/automation@mps3-an536, industrial/automation@renode-cortex-a53, industrial/automation@stm32f407_discovery, mobile/smartphone_arm64@hifive1_rev_b, mobile/smartphone_arm64@mps3-an536, mobile/smartphone_arm64@renode-cortex-a53, mobile/smartphone_arm64@stm32f407_discovery, mobile/smartphone_riscv64@hifive1_rev_b, mobile/smartphone_riscv64@mps3-an536, mobile/smartphone_riscv64@renode-cortex-a53, mobile/smartphone_riscv64@stm32f407_discovery, semiconductor/validation@hifive1_rev_b, semiconductor/validation@mps3-an536, semiconductor/validation@renode-cortex-a53, semiconductor/validation@stm32f407_discovery
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: Board manifest validated (platform/boards/stm32f407_discovery/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: CI QEMU boot contract targets: arm32_rtos_mpu_headless, arm32_rtos_mpu_smp_headless
- Reason examples:
  - board hifive1_rev_b provides up to 1 CPU(s), pack requires 4
  - board mps3-an536 provides up to 2 CPU(s), pack requires 4
  - board renode-cortex-a53 provides up to 1 CPU(s), pack requires 4
  - board stm32f407_discovery provides up to 1 CPU(s), pack requires 4

### `unsupported_hardware:hardware_capability:network`

- Kind: `unsupported_hardware`
- Category: `hardware_capability_missing`
- Component: `None`
- Affected products (1): automotive/gateway
- Affected boards: hifive1_rev_b, mps3-an536, renode-cortex-a53, stm32f407_discovery
- Affected configurations (4): automotive/gateway@hifive1_rev_b, automotive/gateway@mps3-an536, automotive/gateway@renode-cortex-a53, automotive/gateway@stm32f407_discovery
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: Board manifest validated (platform/boards/stm32f407_discovery/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: CI QEMU boot contract targets: arm32_rtos_mpu_headless, arm32_rtos_mpu_smp_headless
- Reason examples:
  - board hifive1_rev_b lacks required hardware: network
  - board mps3-an536 lacks required hardware: network
  - board renode-cortex-a53 lacks required hardware: network
  - board stm32f407_discovery lacks required hardware: network
  - hardware: renode-cortex-a53 has no network

### `unsupported_hardware:hardware_capability:watchdog`

- Kind: `unsupported_hardware`
- Category: `hardware_capability_missing`
- Component: `watchdog_6300esb`
- Affected products (3): automotive/gateway, industrial/automation, industrial/conveyor
- Affected boards: renode-cortex-a53
- Affected configurations (3): automotive/gateway@renode-cortex-a53, industrial/automation@renode-cortex-a53, industrial/conveyor@renode-cortex-a53
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, boot_marker: RT_WATCHDOG: RESTARTED_THE_MACHINE, source: core/drivers/watchdog
- Reason examples:
  - watchdog_6300esb: needs watchdog, which renode-cortex-a53 does not have (required by the pack)
  - watchdog_6300esb: needs watchdog, which renode-cortex-a53 does not have (required by watchdog)

### `unsupported_hardware:memory_capacity_limit:kernel_ram_kib:16384`

- Kind: `unsupported_hardware`
- Category: `memory_capacity_limit`
- Component: `None`
- Affected products (3): mobile/smartphone_arm64, mobile/smartphone_riscv64, mobile/smartphone_x86_64
- Affected boards: hifive1_rev_b, stm32f407_discovery
- Affected configurations (6): mobile/smartphone_arm64@hifive1_rev_b, mobile/smartphone_arm64@stm32f407_discovery, mobile/smartphone_riscv64@hifive1_rev_b, mobile/smartphone_riscv64@stm32f407_discovery, mobile/smartphone_x86_64@hifive1_rev_b, mobile/smartphone_x86_64@stm32f407_discovery
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: Board manifest validated (platform/boards/stm32f407_discovery/board.yaml); not yet verified on emulator/hardware in CI
- Reason examples:
  - board hifive1_rev_b has 16 KiB RAM, pack kernel_ram_kib requires 16384 KiB
  - board stm32f407_discovery has 128 KiB RAM, pack kernel_ram_kib requires 16384 KiB

### `unsupported_hardware:memory_capacity_limit:kernel_ram_kib:2048`

- Kind: `unsupported_hardware`
- Category: `memory_capacity_limit`
- Component: `None`
- Affected products (3): energy/monitoring, industrial/conveyor, industrial/monitor
- Affected boards: hifive1_rev_b, stm32f407_discovery
- Affected configurations (6): energy/monitoring@hifive1_rev_b, energy/monitoring@stm32f407_discovery, industrial/conveyor@hifive1_rev_b, industrial/conveyor@stm32f407_discovery, industrial/monitor@hifive1_rev_b, industrial/monitor@stm32f407_discovery
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: Board manifest validated (platform/boards/stm32f407_discovery/board.yaml); not yet verified on emulator/hardware in CI
- Reason examples:
  - board hifive1_rev_b has 16 KiB RAM, pack kernel_ram_kib requires 2048 KiB
  - board stm32f407_discovery has 128 KiB RAM, pack kernel_ram_kib requires 2048 KiB

### `unsupported_hardware:memory_capacity_limit:kernel_ram_kib:8192`

- Kind: `unsupported_hardware`
- Category: `memory_capacity_limit`
- Component: `None`
- Affected products (5): agriculture/gateway, ai_compute/node, automotive/gateway, industrial/automation, semiconductor/validation
- Affected boards: hifive1_rev_b, stm32f407_discovery
- Affected configurations (10): agriculture/gateway@hifive1_rev_b, agriculture/gateway@stm32f407_discovery, ai_compute/node@hifive1_rev_b, ai_compute/node@stm32f407_discovery, automotive/gateway@hifive1_rev_b, automotive/gateway@stm32f407_discovery, industrial/automation@hifive1_rev_b, industrial/automation@stm32f407_discovery, semiconductor/validation@hifive1_rev_b, semiconductor/validation@stm32f407_discovery
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: Board manifest validated (platform/boards/stm32f407_discovery/board.yaml); not yet verified on emulator/hardware in CI
- Reason examples:
  - board hifive1_rev_b has 16 KiB RAM, pack kernel_ram_kib requires 8192 KiB
  - board stm32f407_discovery has 128 KiB RAM, pack kernel_ram_kib requires 8192 KiB

### `unsupported_hardware:memory_capacity_limit:ram_kib:1048576`

- Kind: `unsupported_hardware`
- Category: `memory_capacity_limit`
- Component: `None`
- Affected products (2): ai_compute/node, mobile/smartphone_arm64
- Affected boards: hifive1_rev_b, mps3-an536, qemu-virt-arm32, qemu-virt-riscv32, stm32f407_discovery
- Affected configurations (10): ai_compute/node@hifive1_rev_b, ai_compute/node@mps3-an536, ai_compute/node@qemu-virt-arm32, ai_compute/node@qemu-virt-riscv32, ai_compute/node@stm32f407_discovery, mobile/smartphone_arm64@hifive1_rev_b, mobile/smartphone_arm64@mps3-an536, mobile/smartphone_arm64@qemu-virt-arm32, mobile/smartphone_arm64@qemu-virt-riscv32, mobile/smartphone_arm64@stm32f407_discovery
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: Board manifest validated (platform/boards/stm32f407_discovery/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: CI QEMU boot contract targets: arm32_edge_headless, arm32_edge_headless_linux, arm32_mmu_lite_headless, arm32_mmu_lite_smp_headless, board_qualification: CI QEMU boot contract targets: arm32_rtos_mpu_headless, arm32_rtos_mpu_smp_headless, board_qualification: CI QEMU boot contract targets: riscv32_edge_headless, riscv32_mmu_lite_headless, riscv32_mmu_lite_smp_headless
- Reason examples:
  - board hifive1_rev_b has 16 KiB RAM, pack resource_policy.ram_kib requires 1048576 KiB
  - board mps3-an536 has 262144 KiB RAM, pack resource_policy.ram_kib requires 1048576 KiB
  - board qemu-virt-arm32 has 524288 KiB RAM, pack resource_policy.ram_kib requires 1048576 KiB
  - board qemu-virt-riscv32 has 262144 KiB RAM, pack resource_policy.ram_kib requires 1048576 KiB
  - board stm32f407_discovery has 128 KiB RAM, pack resource_policy.ram_kib requires 1048576 KiB

### `unsupported_hardware:memory_capacity_limit:ram_kib:131072`

- Kind: `unsupported_hardware`
- Category: `memory_capacity_limit`
- Component: `None`
- Affected products (3): agriculture/gateway, automotive/gateway, energy/monitoring
- Affected boards: hifive1_rev_b, stm32f407_discovery
- Affected configurations (6): agriculture/gateway@hifive1_rev_b, agriculture/gateway@stm32f407_discovery, automotive/gateway@hifive1_rev_b, automotive/gateway@stm32f407_discovery, energy/monitoring@hifive1_rev_b, energy/monitoring@stm32f407_discovery
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: Board manifest validated (platform/boards/stm32f407_discovery/board.yaml); not yet verified on emulator/hardware in CI
- Reason examples:
  - board hifive1_rev_b has 16 KiB RAM, pack resource_policy.ram_kib requires 131072 KiB
  - board stm32f407_discovery has 128 KiB RAM, pack resource_policy.ram_kib requires 131072 KiB

### `unsupported_hardware:memory_capacity_limit:ram_kib:524288`

- Kind: `unsupported_hardware`
- Category: `memory_capacity_limit`
- Component: `None`
- Affected products (3): mobile/smartphone_riscv64, mobile/smartphone_x86_64, semiconductor/validation
- Affected boards: hifive1_rev_b, mps3-an536, qemu-virt-riscv32, stm32f407_discovery
- Affected configurations (12): mobile/smartphone_riscv64@hifive1_rev_b, mobile/smartphone_riscv64@mps3-an536, mobile/smartphone_riscv64@qemu-virt-riscv32, mobile/smartphone_riscv64@stm32f407_discovery, mobile/smartphone_x86_64@hifive1_rev_b, mobile/smartphone_x86_64@mps3-an536, mobile/smartphone_x86_64@qemu-virt-riscv32, mobile/smartphone_x86_64@stm32f407_discovery, semiconductor/validation@hifive1_rev_b, semiconductor/validation@mps3-an536, semiconductor/validation@qemu-virt-riscv32, semiconductor/validation@stm32f407_discovery
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: Board manifest validated (platform/boards/stm32f407_discovery/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: CI QEMU boot contract targets: arm32_rtos_mpu_headless, arm32_rtos_mpu_smp_headless, board_qualification: CI QEMU boot contract targets: riscv32_edge_headless, riscv32_mmu_lite_headless, riscv32_mmu_lite_smp_headless
- Reason examples:
  - board hifive1_rev_b has 16 KiB RAM, pack resource_policy.ram_kib requires 524288 KiB
  - board mps3-an536 has 262144 KiB RAM, pack resource_policy.ram_kib requires 524288 KiB
  - board qemu-virt-riscv32 has 262144 KiB RAM, pack resource_policy.ram_kib requires 524288 KiB
  - board stm32f407_discovery has 128 KiB RAM, pack resource_policy.ram_kib requires 524288 KiB

### `unsupported_hardware:memory_capacity_limit:ram_kib:65536`

- Kind: `unsupported_hardware`
- Category: `memory_capacity_limit`
- Component: `None`
- Affected products (3): industrial/automation, industrial/conveyor, industrial/monitor
- Affected boards: hifive1_rev_b, stm32f407_discovery
- Affected configurations (6): industrial/automation@hifive1_rev_b, industrial/automation@stm32f407_discovery, industrial/conveyor@hifive1_rev_b, industrial/conveyor@stm32f407_discovery, industrial/monitor@hifive1_rev_b, industrial/monitor@stm32f407_discovery
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: Board manifest validated (platform/boards/stm32f407_discovery/board.yaml); not yet verified on emulator/hardware in CI
- Reason examples:
  - board hifive1_rev_b has 16 KiB RAM, pack resource_policy.ram_kib requires 65536 KiB
  - board stm32f407_discovery has 128 KiB RAM, pack resource_policy.ram_kib requires 65536 KiB

### `unsupported_hardware:memory_model_incompatible:MMU_FULL`

- Kind: `unsupported_hardware`
- Category: `memory_model_incompatible`
- Component: `None`
- Affected products (5): ai_compute/node, mobile/smartphone_arm64, mobile/smartphone_riscv64, mobile/smartphone_x86_64, semiconductor/validation
- Affected boards: hifive1_rev_b, mps3-an536, qemu-virt-arm32, qemu-virt-riscv32, stm32f407_discovery
- Affected configurations (25): ai_compute/node@hifive1_rev_b, ai_compute/node@mps3-an536, ai_compute/node@qemu-virt-arm32, ai_compute/node@qemu-virt-riscv32, ai_compute/node@stm32f407_discovery, mobile/smartphone_arm64@hifive1_rev_b, mobile/smartphone_arm64@mps3-an536, mobile/smartphone_arm64@qemu-virt-arm32, mobile/smartphone_arm64@qemu-virt-riscv32, mobile/smartphone_arm64@stm32f407_discovery, mobile/smartphone_riscv64@hifive1_rev_b, mobile/smartphone_riscv64@mps3-an536, mobile/smartphone_riscv64@qemu-virt-arm32, mobile/smartphone_riscv64@qemu-virt-riscv32, mobile/smartphone_riscv64@stm32f407_discovery, mobile/smartphone_x86_64@hifive1_rev_b, mobile/smartphone_x86_64@mps3-an536, mobile/smartphone_x86_64@qemu-virt-arm32, mobile/smartphone_x86_64@qemu-virt-riscv32, mobile/smartphone_x86_64@stm32f407_discovery, semiconductor/validation@hifive1_rev_b, semiconductor/validation@mps3-an536, semiconductor/validation@qemu-virt-arm32, semiconductor/validation@qemu-virt-riscv32, semiconductor/validation@stm32f407_discovery
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: Board manifest validated (platform/boards/stm32f407_discovery/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: CI QEMU boot contract targets: arm32_edge_headless, arm32_edge_headless_linux, arm32_mmu_lite_headless, arm32_mmu_lite_smp_headless, board_qualification: CI QEMU boot contract targets: arm32_rtos_mpu_headless, arm32_rtos_mpu_smp_headless, board_qualification: CI QEMU boot contract targets: riscv32_edge_headless, riscv32_mmu_lite_headless, riscv32_mmu_lite_smp_headless
- Reason examples:
  - board hifive1_rev_b supports PMP_ONLY, not MMU_FULL
  - board mps3-an536 supports MPU_ONLY, not MMU_FULL
  - board qemu-virt-arm32 supports MMU_LITE, MPU_ONLY, not MMU_FULL
  - board qemu-virt-riscv32 supports MMU_LITE, MPU_ONLY, not MMU_FULL
  - board stm32f407_discovery supports MPU_ONLY, not MMU_FULL

### `unsupported_hardware:memory_model_incompatible:MMU_LITE`

- Kind: `unsupported_hardware`
- Category: `memory_model_incompatible`
- Component: `None`
- Affected products (5): agriculture/gateway, automotive/gateway, industrial/automation, industrial/conveyor, industrial/monitor
- Affected boards: hifive1_rev_b, mps3-an536, renode-cortex-a53, stm32f407_discovery
- Affected configurations (20): agriculture/gateway@hifive1_rev_b, agriculture/gateway@mps3-an536, agriculture/gateway@renode-cortex-a53, agriculture/gateway@stm32f407_discovery, automotive/gateway@hifive1_rev_b, automotive/gateway@mps3-an536, automotive/gateway@renode-cortex-a53, automotive/gateway@stm32f407_discovery, industrial/automation@hifive1_rev_b, industrial/automation@mps3-an536, industrial/automation@renode-cortex-a53, industrial/automation@stm32f407_discovery, industrial/conveyor@hifive1_rev_b, industrial/conveyor@mps3-an536, industrial/conveyor@renode-cortex-a53, industrial/conveyor@stm32f407_discovery, industrial/monitor@hifive1_rev_b, industrial/monitor@mps3-an536, industrial/monitor@renode-cortex-a53, industrial/monitor@stm32f407_discovery
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: Board manifest validated (platform/boards/stm32f407_discovery/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: CI QEMU boot contract targets: arm32_rtos_mpu_headless, arm32_rtos_mpu_smp_headless
- Reason examples:
  - board hifive1_rev_b supports PMP_ONLY, not MMU_LITE
  - board mps3-an536 supports MPU_ONLY, not MMU_LITE
  - board renode-cortex-a53 supports MMU_FULL, not MMU_LITE
  - board stm32f407_discovery supports MPU_ONLY, not MMU_LITE

### `unsupported_hardware:memory_model_incompatible:MPU_ONLY`

- Kind: `unsupported_hardware`
- Category: `memory_model_incompatible`
- Component: `None`
- Affected products (1): energy/monitoring
- Affected boards: hifive1_rev_b, qemu-virt-arm64, qemu-virt-x86_64, renode-cortex-a53
- Affected configurations (4): energy/monitoring@hifive1_rev_b, energy/monitoring@qemu-virt-arm64, energy/monitoring@qemu-virt-x86_64, energy/monitoring@renode-cortex-a53
- Direct dependencies: none
- Transitive dependencies: none
- Requires first: `False` (no prior blockers)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, board_qualification: Board manifest validated (platform/boards/hifive1_rev_b/board.yaml); not yet verified on emulator/hardware in CI, board_qualification: CI QEMU boot contract targets: arm64_desktop_headless, arm64_desktop_headless_linux, arm64_desktop_smp_headless, arm64_industrial_conveyor_headless, arm64_industrial_monitor_headless (+6 more), board_qualification: CI QEMU boot contract targets: x86_64_desktop_gui, x86_64_desktop_headless, x86_64_desktop_headless_linux, x86_64_desktop_smp_fault_headless, x86_64_desktop_smp_headless (+3 more)
- Reason examples:
  - board hifive1_rev_b supports PMP_ONLY, not MPU_ONLY
  - board qemu-virt-arm64 supports MMU_FULL, MMU_LITE, not MPU_ONLY
  - board qemu-virt-x86_64 supports MMU_FULL, MMU_LITE, not MPU_ONLY
  - board renode-cortex-a53 supports MMU_FULL, not MPU_ONLY

### `wrong_pack:component_dependency_missing:watchdog: needs watchdog_6300esb, which the image does not have (required by the pack)`

- Kind: `wrong_pack`
- Category: `component_dependency_missing`
- Component: `watchdog`
- Affected products (3): automotive/gateway, industrial/automation, industrial/conveyor
- Affected boards: renode-cortex-a53
- Affected configurations (3): automotive/gateway@renode-cortex-a53, industrial/automation@renode-cortex-a53, industrial/conveyor@renode-cortex-a53
- Direct dependencies: watchdog_6300esb
- Transitive dependencies: none
- Requires first: `True` (missing_evidence:missing_boot_evidence:watchdog_6300esb, unsupported_hardware:hardware_capability:watchdog)
- Evidence references: board_qualification: 1 target YAML(s) present; no CI boot-contract verification yet, boot_marker: RT_WATCHDOG: RESTARTED_THE_MACHINE, source: core/kernel/src/device/watchdog.c
- Reason examples:
  - watchdog: needs watchdog_6300esb, which the image does not have (required by the pack)

## Optional Component Omissions

| Component | Affected products | Reasons |
|---|---|---|
| can_loopback | automotive/gateway | automotive/gateway@qemu-virt-arm64: is not shown at work by any boot test on qemu-virt-arm64 with MMU_LITE and the static runtime |
| fpga_manager | semiconductor/validation | semiconductor/validation@qemu-virt-x86_64: is not shown at work by any boot test on qemu-virt-x86_64 with MMU_FULL and the full runtime |
| i2c_core | agriculture/gateway, industrial/automation | agriculture/gateway@virt: is not shown at work by any boot test on virt with MMU_LITE and the static runtime; industrial/automation@qemu-virt-arm64: is not shown at work by any boot test on qemu-virt-arm64 with MMU_LITE and the static runtime |
| iommu | semiconductor/validation | semiconductor/validation@qemu-virt-x86_64: is not shown at work by any boot test on qemu-virt-x86_64 with MMU_FULL and the full runtime |
| network_stack | ai_compute/node, automotive/gateway | ai_compute/node@qemu-virt-x86_64: cannot be put into an image yet (it is not in the services catalog); automotive/gateway@qemu-virt-arm64: cannot be put into an image yet (it is not in the services catalog) |
| nvme | semiconductor/validation | semiconductor/validation@qemu-virt-x86_64: is not shown at work by any boot test on qemu-virt-x86_64 with MMU_FULL and the full runtime |
| opc_ua | industrial/automation | industrial/automation@qemu-virt-arm64: is not written yet |
| someip | automotive/gateway | automotive/gateway@qemu-virt-arm64: is not written yet |
| spi_core | industrial/automation | industrial/automation@qemu-virt-arm64: is not shown at work by any boot test on qemu-virt-arm64 with MMU_LITE and the static runtime |
| storagemgr | semiconductor/validation | semiconductor/validation@qemu-virt-x86_64: is not shown at work by any boot test on qemu-virt-x86_64 with MMU_FULL and the full runtime |
| telemetrymgr | ai_compute/node, semiconductor/validation | ai_compute/node@qemu-virt-x86_64: is not shown at work by any boot test on qemu-virt-x86_64 with MMU_FULL and the full runtime; semiconductor/validation@qemu-virt-x86_64: is not shown at work by any boot test on qemu-virt-x86_64 with MMU_FULL and the full runtime |
| time_sync | agriculture/gateway, energy/monitoring, industrial/automation | agriculture/gateway@virt: cannot be put into an image yet (it is not in the services catalog); energy/monitoring@hifive1_rev_b: cannot be put into an image yet (it is not in the services catalog); energy/monitoring@qemu-virt-riscv32: cannot be put into an image yet (it is not in the services catalog); energy/monitoring@virt: cannot be put into an image yet (it is not in the services catalog); industrial/automation@qemu-virt-arm64: cannot be put into an image yet (it is not in the services catalog) |
| virtio_net | automotive/gateway | automotive/gateway@qemu-virt-arm64: is not shown at work by any boot test on qemu-virt-arm64 with MMU_LITE and the static runtime |

## Mandatory Security Components

| Component | Included in products | Excluded by products | Refused products |
|---|---|---|---|
| capability_checks | agriculture/gateway, ai_compute/node, automotive/gateway, energy/monitoring, industrial/automation, industrial/conveyor, industrial/monitor, mobile/smartphone_arm64, mobile/smartphone_riscv64, mobile/smartphone_x86_64, semiconductor/validation | none | none |
| memory_protection | agriculture/gateway, ai_compute/node, automotive/gateway, energy/monitoring, industrial/automation, industrial/conveyor, industrial/monitor, mobile/smartphone_arm64, mobile/smartphone_riscv64, mobile/smartphone_x86_64, semiconductor/validation | none | none |
| privilege_checks | agriculture/gateway, ai_compute/node, automotive/gateway, energy/monitoring, industrial/automation, industrial/conveyor, industrial/monitor, mobile/smartphone_arm64, mobile/smartphone_riscv64, mobile/smartphone_x86_64, semiconductor/validation | none | none |
