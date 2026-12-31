# Product Portfolio Compatibility Matrix (BH-DEL-015A)

- Source revision: `b08be5c8fc1f8d633bbfc269fee20192c0661469`
- Input checksum: `93e87cd346ad8ee7cc4fbffa191e3af4674ee2879a5389cb477643593edb998f`
- Selection: industry=all, arch=all, board=all, all_combinations=False

> This report is analytical evidence derived from repository configuration only. RESOLVED proves component resolution for the declared board and profiles; it does not prove the product was built, booted, emulator-qualified, hardware-qualified or is production-ready. No build, emulator or hardware test was executed to produce this report.

## Summary

| Metric | Count |
|---|---|
| BLOCKED | 9 |
| REFUSED | 0 |
| RESOLVED | 2 |
| boards | 9 |
| configurations | 11 |
| declared_combinations | 11 |
| hardware_qualified | 0 |
| plan_ready | 2 |
| products | 11 |
| runtime_qualified | 0 |
| targets | 94 |

## Matrix

| Product | Industry | Board | Arch | Memory | Execution | CPUs | Result | Target | Plan ready | Board evidence |
|---|---|---|---|---|---|---|---|---|---|---|
| agriculture/gateway | agriculture | virt | riscv64 | MMU_LITE | RT | 4 | BLOCKED | MISSING_TARGET | False | EMULATOR_VERIFIED |
| ai_compute/node | ai_compute | qemu-virt-x86_64 | x86_64 | MMU_FULL | GP | 4 | BLOCKED | MISSING_TARGET | False | EMULATOR_VERIFIED |
| automotive/gateway | automotive | qemu-virt-arm64 | arm64 | MMU_LITE | RT | 4 | BLOCKED | MISSING_TARGET | False | EMULATOR_VERIFIED |
| energy/monitoring | energy | virt | riscv32 | MPU_ONLY | RT | 1 | BLOCKED | MISSING_TARGET | False | EMULATOR_VERIFIED |
| industrial/automation | industrial | qemu-virt-arm64 | arm64 | MMU_LITE | RT | 4 | BLOCKED | MISSING_TARGET | False | EMULATOR_VERIFIED |
| industrial/conveyor | industrial | qemu-virt-arm64 | arm64 | MMU_LITE | RT | 1 | RESOLVED | delivery/targets/qemu/arm64_industrial_conveyor_headless.yaml | True | EMULATOR_VERIFIED |
| industrial/monitor | industrial | qemu-virt-arm64 | arm64 | MMU_LITE | RT | 1 | RESOLVED | delivery/targets/qemu/arm64_industrial_monitor_headless.yaml | True | EMULATOR_VERIFIED |
| mobile/smartphone_arm64 | mobile | qemu-virt-arm64 | arm64 | MMU_FULL | MIX | 4 | BLOCKED | MISSING_TARGET | False | EMULATOR_VERIFIED |
| mobile/smartphone_riscv64 | mobile | virt | riscv64 | MMU_FULL | MIX | 4 | BLOCKED | MISSING_TARGET | False | EMULATOR_VERIFIED |
| mobile/smartphone_x86_64 | mobile | qemu-virt-x86_64 | x86_64 | MMU_FULL | MIX | 2 | BLOCKED | MISSING_TARGET | False | EMULATOR_VERIFIED |
| semiconductor/validation | semiconductor | qemu-virt-x86_64 | x86_64 | MMU_FULL | GP | 4 | BLOCKED | MISSING_TARGET | False | EMULATOR_VERIFIED |

## Top Common Blockers (advisory)

> Ranking is analytical advice based on the number of distinct affected products and affected configurations. It is not an estimate of implementation effort, schedule, or product completion.

| Rank | Blocker | Component | Affected products | Configurations | Requires first |
|---|---|---|---|---|---|
| 1 | missing_evidence:missing_boot_evidence:memory_protection | memory_protection | 5 | 5 | False |
| 2 | missing_evidence:missing_boot_evidence:privilege_checks | privilege_checks | 5 | 5 | False |
| 3 | missing_evidence:missing_boot_evidence:virtio_net | virtio_net | 3 | 3 | False |
| 4 | unfinished:missing_component_implementation:modbus | modbus | 2 | 2 | False |
| 5 | missing_evidence:missing_boot_evidence:accelmgr | accelmgr | 1 | 1 | False |
| 6 | missing_evidence:missing_boot_evidence:can_core | can_core | 1 | 1 | False |
| 7 | missing_evidence:missing_acceptance_evidence:energy_logger | energy_logger | 1 | 1 | True |
| 8 | missing_evidence:missing_acceptance_evidence:field_gateway | field_gateway | 1 | 1 | True |
| 9 | missing_evidence:missing_boot_evidence:gpio_core | gpio_core | 1 | 1 | False |
| 10 | missing_evidence:missing_acceptance_evidence:inference_server | inference_server | 1 | 1 | True |
| 11 | missing_evidence:missing_acceptance_evidence:instrument_sequencer | instrument_sequencer | 1 | 1 | True |
| 12 | missing_evidence:missing_boot_evidence:iommu | iommu | 1 | 1 | False |
| 13 | missing_evidence:missing_boot_evidence:nvme | nvme | 1 | 1 | False |
| 14 | missing_evidence:missing_boot_evidence:sensor_hub | sensor_hub | 1 | 1 | True |
| 15 | missing_evidence:missing_boot_evidence:service_supervision | service_supervision | 1 | 1 | False |
| 16 | missing_evidence:missing_acceptance_evidence:vehicle_gateway | vehicle_gateway | 1 | 1 | True |
| 17 | missing_evidence:missing_boot_evidence:virt_can | virt_can | 1 | 1 | True |
| 18 | missing_evidence:missing_boot_evidence:watchdog | watchdog | 1 | 1 | True |
| 19 | missing_evidence:missing_boot_evidence:watchdog_6300esb | watchdog_6300esb | 1 | 1 | False |
| 20 | unfinished:missing_service_integration:can_manager | can_manager | 1 | 1 | True |
| 21 | unfinished:missing_component_implementation:energy_logger | energy_logger | 1 | 1 | False |
| 22 | unfinished:missing_component_implementation:field_gateway | field_gateway | 1 | 1 | True |
| 23 | unfinished:missing_component_implementation:guaranteed_execution_time | guaranteed_execution_time | 1 | 1 | False |
| 24 | unfinished:missing_component_implementation:inference_server | inference_server | 1 | 1 | True |
| 25 | unfinished:missing_component_implementation:instrument_sequencer | instrument_sequencer | 1 | 1 | False |
