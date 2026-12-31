# Product Portfolio Compatibility Matrix (BH-DEL-015A)

`tools/product/portfolio_matrix.py` builds a deterministic compatibility matrix and
dependency analysis over the existing repository authorities:

- product packs: `delivery/packs/<industry>/<name>.yaml`
- component registry: `delivery/packs/components.yaml` via `tools.pack_resolver.registry`
- unified board catalogue: `tools.board.catalogue`
- canonical board-pack compatibility checker: `tools.pack_resolver.compat.validate_pack_for_board`
- product planner and target selector: `tools.product.planner`, `tools.product.target_selector`

It does not add a second dependency resolver, board catalogue, build system or
emulator runner. It reads repository files only. It never runs CMake, a compiler,
QEMU, Renode or hardware tools.

## Honesty rules

- `RESOLVED` means only that component resolution succeeded for the selected board.
- `RESOLVED` is not proof that a product is built, booted, emulator-qualified,
  hardware-qualified, fast, small or production-ready. Every configuration records
  `production_ready: false`, `runtime_qualified: false`, `hardware_qualified: false`,
  `emulator_verified: false` and `built: false`.
- Existing board qualification evidence from the unified board catalogue is shown
  separately as `qualification_evidence.board_qualification_status` and evidence text.
- A pack's declared architecture and profiles are never rewritten to force a match.
  Alternative board combinations are evaluated against the pack's declared values.
- The ranked backlog is analytical advice based on distinct affected products and
  affected configurations. It is not an estimate of implementation effort, schedule
  or product completion. The tool never creates GitHub issues.

## Usage (Linux / WSL / macOS)

Run the matrix for the declared pack/board combinations (fast default):

```bash
python3 -m tools.product.portfolio_matrix --format json \
  --report build/portfolio/product-matrix.json

python3 -m tools.product.portfolio_matrix --format markdown \
  --report build/portfolio/product-matrix.md
```

Evaluate every pack against every discovered board (pack profiles stay unchanged):

```bash
python3 -m tools.product.portfolio_matrix --all --format json
```

Filter by industry, architecture or board:

```bash
python3 -m tools.product.portfolio_matrix --industry automotive --format markdown
python3 -m tools.product.portfolio_matrix --arch arm64 --format text
python3 -m tools.product.portfolio_matrix --board qemu-virt-arm64 --format json
```

Ranked common blockers (evaluates all boards for the selected products unless a
filter restricts it):

```bash
python3 -m tools.product.portfolio_matrix --blockers --format json \
  --report build/portfolio/common-blockers.json

python3 -m tools.product.portfolio_matrix --blockers --industry automotive --format markdown
```

Dependency summary:

```bash
python3 -m tools.product.portfolio_matrix --deps --format json \
  --report build/portfolio/dependency-summary.json
```

Optional CSV export of the matrix:

```bash
python3 -m tools.product.portfolio_matrix --csv build/portfolio/product-matrix.csv
```

Compare two generated JSON reports:

```bash
python3 -m tools.product.portfolio_matrix --compare before.json after.json --format markdown
python3 -m tools.product.portfolio_matrix --compare before.json after.json --format json
```

### Windows PowerShell

Use the same commands with `python` (or `py -3`):

```powershell
python -m tools.product.portfolio_matrix --format json `
  --report build/portfolio/product-matrix.json

python -m tools.product.portfolio_matrix --industry automotive --format markdown

python -m tools.product.portfolio_matrix --blockers --format markdown `
  --report build/portfolio/common-blockers.md

python -m tools.product.portfolio_matrix --compare before.json after.json --format json
```

Prerequisites: Python 3.10+ with the repository dependencies (`pyyaml`, `jsonschema`).
No native toolchain, QEMU or Renode is required.

## Commands and exit codes

`--format` accepts `text` (default), `markdown` or `json`. `--report PATH` also
writes the rendered output to a file. Exit codes: `0` analysis completed, `2` tool
error, invalid filter or malformed input.

## Matrix fields per configuration

Each entry in `configurations` records separate results for:

- product identity (`product.pack`, `product.name`, `product.industry`)
- board identity (`board.board_id`, `board.display_name`, `board.qualification_status`)
- architecture, memory protection model, execution profile, runtime model and personality
- requested CPU count and required/available/missing hardware capabilities
- component resolution: declared required/optional/excluded per section, included
  components, applied exclusions, optional components left out, missing implementations
  and per-component boot evidence (`shown_by`)
- canonical compatibility result: `RESOLVED`, `BLOCKED` or `REFUSED`, with canonical
  `refused_because`, `blocked_because` and `problems` kinds
- target availability: selected target, candidates, mismatch reasons
- product planning readiness (`product_planning.plan_ready`)
- existing qualification evidence and honest status flags

## Ranked common blockers

`--blockers` writes a `product_blocker_report` containing:

- `blockers`: deduplicated blocker entries with canonical component id, kind,
  category, affected products (distinct industry products), affected boards and
  configurations, direct/transitive dependencies, evidence references and
  `requires_first`/`depends_on_blockers`
- `ranked_backlog`: ranked list with `advisory_only: true` and an explicit advisory note
- `optional_omissions`: optional components the resolver left out, with reasons
- `security_components`: mandatory security components and which products include,
  exclude or are refused for them

Board combinations do not multiply the product count. For example, one unfinished
component required by two products on four boards reports
`affected_product_count: 2` and `affected_configuration_count: 8`.

## Report comparison

`--compare` compares semantic configuration data and separates it from report
metadata/format differences (`schema_version`, `kind`, `source_revision`,
`inputs_sha256`). Report categories include newly resolved, newly blocked, newly
refused, added/removed packs, boards and configurations, component dependency
changes, changed required/excluded components, new security-policy conflicts and
changed declared qualification evidence. When only metadata differs, the result has
`reporting_only: true` and `summary.semantic_changes: 0`. It never reports a product
as smaller or faster because no artifact measurements are collected.

## Deterministic output

Output is sorted and contains no timestamps or durations. Reports include
`source_revision` (Git commit when available) and `inputs_sha256`. Two consecutive
runs over the same repository state produce byte-identical JSON/Markdown/text.

## Known limitations

- Analysis is read-only configuration analysis. It does not measure kernel image
  size, RAM use, boot time or benchmark performance, and it does not compile or run
  any target.
- Existing board qualification status comes from the unified board catalogue's CI
  boot-contract mapping; it is not physical hardware qualification.
- Blocker categories are derived from canonical resolver and compatibility reason
  strings. New reason wording in those APIs needs a matching category update.
- The default matrix evaluates declared pack/board combinations only. Use `--all`
  or `--blockers` to evaluate alternative boards.
- Synthetic unit tests prove analysis logic, not kernel, board or toolchain behavior.
