# BH-DEL-015A — Product Compatibility Matrix and Portfolio Dependency Analysis

## Scope

Implemented a read-only, deterministic portfolio analysis engine over existing
pack, board, target and compatibility authorities:

- `tools/product/portfolio_matrix.py`: discovery, matrix generation, blocker
  aggregation, dependency summary, report comparison, CSV export, Markdown/JSON/text
  rendering and CLI (`python3 -m tools.product.portfolio_matrix`).
- `quality/tests/product/test_portfolio_matrix.py`: 26 focused tests using synthetic
  fixtures plus actual-repository integration and CLI tests.
- `docs/dev/product-portfolio-matrix.md`: Linux/WSL and Windows PowerShell usage,
  options, report fields and limitations.
- `docs/reviews/BH-DEL-015A-product-matrix.json` / `.md`: generated matrix for the
  actual developer inventory (declared pack/board combinations).
- `docs/reviews/BH-DEL-015A-common-blockers.json` / `.md`: ranked common blockers
  across all boards and products (analytical advice only).
- `docs/reviews/BH-DEL-015A-dependency-summary.json`: dependency graph summary,
  missing implementations, mandatory security components and product dependencies.

No kernel, architecture, drivers, scheduler, memory management, personalities,
syscall tooling, board qualification runner, AI inference, pack definitions,
component registry or target configurations were modified. No build, compiler,
emulator or hardware tool was executed.

## Observed repository inventory

Base commit: `b08be5c8fc1f8d633bbfc269fee20192c0661469`.

Declared pack/board matrix (`python3 -m tools.product.portfolio_matrix --format json`):

| Metric | Value |
|---|---|
| Products discovered | 11 across 7 industries |
| Boards discovered | 9 |
| Target YAML files discovered | 94 |
| Declared configurations | 11 |
| `RESOLVED` | 2 (`industrial/conveyor`, `industrial/monitor`) |
| `BLOCKED` | 9 |
| `REFUSED` | 0 |
| `plan_ready` | 2 |
| `runtime_qualified` / `hardware_qualified` | 0 / 0 |

Only `industrial/conveyor` and `industrial/monitor` resolve and select a pack-bound
target (`arm64_industrial_conveyor_headless`, `arm64_industrial_monitor_headless`).
The other 9 products are `BLOCKED` by canonical resolution blockers (unfinished
components, missing boot evidence, missing acceptance tests or services-catalog
integration). Their target availability is `MISSING_TARGET` because only two target
YAMLs declare a `pack:` binding.

All boards were read from the unified board catalogue. Existing catalogue
qualification status and evidence are reported separately from component
resolution; no product is reported as built, booted, emulator-qualified,
hardware-qualified or production-ready.

## Common blocker analysis (analytical advice)

`python3 -m tools.product.portfolio_matrix --blockers --format json` evaluated all
pack/board combinations without rewriting pack profiles. Result: 69 deduplicated
blockers, 13 optional component omissions and 88 registry components with 0
dependency cycles. All 11 products are affected by at least one blocker across the
full board matrix.

Top ranked entries (advisory only; not an effort or schedule estimate):

| Rank | Blocker | Affected products | Configurations | Requires first |
|---|---|---|---|---|
| 1 | `missing_evidence:missing_boot_evidence:memory_protection` | 10 | 12 | false |
| 2 | `missing_evidence:missing_boot_evidence:privilege_checks` | 10 | 12 | false |
| 3 | `unsupported_hardware:cpu_count_limit:requires:4` | 7 | 28 | false |
| 4 | `missing_evidence:missing_boot_evidence:capability_checks` | 6 | 7 | false |
| 5 | `unsupported_hardware:architecture_incompatible:arm64` | 5 | 35 | false |
| 6 | `unsupported_hardware:memory_model_incompatible:MMU_FULL` | 5 | 25 | false |
| 7 | `unsupported_hardware:memory_model_incompatible:MMU_LITE` | 5 | 20 | false |
| 8 | `unsupported_hardware:memory_capacity_limit:kernel_ram_kib:8192` | 5 | 10 | false |
| 9 | `missing_evidence:missing_boot_evidence:monotonic_time` | 5 | 6 | false |
| 10 | `missing_evidence:missing_boot_evidence:program_restart` | 5 | 6 | false |
| 11 | `missing_evidence:missing_boot_evidence:rt_task` | 5 | 6 | false |
| 12 | `missing_evidence:missing_boot_evidence:watchdog` | 5 | 6 | true |

Repeated blockers across boards are aggregated into one entry. Product impact counts
use distinct pack IDs, not board combinations.

Missing component implementations reported by the dependency summary: `energy_logger`,
`field_gateway`, `guaranteed_execution_time`, `inference_server`,
`instrument_sequencer`, `modbus`, `mqtt`, `opc_ua`, `scpi`, `someip`, `trusted_boot`,
`uds`, `vehicle_gateway`.

## Verification evidence

| Check | Command | Status |
|---|---|---|
| New focused tests | `python3 -m pytest quality/tests/product/test_portfolio_matrix.py -q` | PASS (26 passed) |
| Existing pack-resolver, product and board catalogue/validation tests combined with new tests | `python3 -m pytest quality/tests/product/test_portfolio_matrix.py quality/tests/product/test_product_builder.py quality/tests/product/test_target_product_manifest.py quality/tests/pack_resolver quality/tests/board/test_board_catalogue.py quality/tests/board/test_board_validate.py -q` | PASS (255 passed) |
| Syscall ABI checker | `python3 tools/abi/syscall_abi.py --check` | PASS (clean) |
| Repository verifier linters | `python3 tools/agents/verify.py --changed-files <task files> --linters-only` | PASS (all applicable gates; syscall ABI skipped: no ABI change) |
| Actual developer matrix | `python3 -m tools.product.portfolio_matrix --format json` | PASS (analysis completed) |
| Determinism | two consecutive JSON generations compared with `cmp`, and compared with committed report | PASS (byte-identical) |
| Unrelated board tests needing optional Jinja2 fixtures | `quality/tests/board/test_linker_generator.py`, `test_user_xip_fixture.py`, `test_xip_layout.py` | BLOCKED (host lacks `jinja2`; not installed per task constraints; unrelated to this change) |

The new test suite covers: dynamic discovery, valid combination, architecture
mismatch, wrong memory model, insufficient RAM, insufficient CPU count, missing
hardware capability, unfinished component, missing boot evidence, unknown component,
missing target configuration, direct and transitive dependencies, dependency cycle
handling, duplicate blocker aggregation, required/excluded conflict, mandatory
security exclusion, optional omission, newly resolved, newly blocked, newly refused,
new security-policy conflict, reporting-format-only comparison, deterministic output,
malformed input and honest qualification status.

## Limitations

- This is configuration analysis only. No build, QEMU, Renode or hardware execution
  occurred, and no runtime or physical-hardware qualification is claimed.
- `RESOLVED` means component resolution only; it does not prove a working product or
  artifact measurements.
- Blocker categories are derived from canonical reason strings in the resolver and
  compatibility checker.
- Existing board qualification evidence is inherited from the unified board
  catalogue; it is not re-verified by this tool.
