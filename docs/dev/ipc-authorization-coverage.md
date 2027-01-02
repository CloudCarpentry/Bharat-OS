# Static IPC Authorization and Capability Evidence Coverage (BH-CAP-P0-004A)

`tools/verify/ipc_authorization_coverage.py` is a static, Python-only inventory and
evidence-discovery tool for IPC service operations and authorization/capability
evidence. It does **not** verify runtime security, implement authorization,
change capabilities or IPC, or modify ADR-056.

## What it does

- Prioritizes the five foundational services: `namesvc`, `process_manager`,
  `servicemgr`, `vm_manager`, and `devmgr`.
- Auto-discovers additional leaf service directories under `core/services/`
  when a supported opcode switch/branch dispatch pattern is found.
- Extracts operation symbols, numeric opcodes from indexed headers, dispatchers,
  handlers, source file/line references, guards, contract declarations, and
  operation scope (production vs test references).
- Extracts separate static evidence dimensions:
  - operation registered,
  - authorization mechanism found (direct call, bounded helper chain, inline
    envelope/authority check, ownership/provenance evidence),
  - authorization contract identified (descriptor table and canonical
    dispatch helper when linked),
  - capability type requirements, required rights, scope checks,
  - sender identity and provenance,
  - resource ownership / object identity,
  - revocation or liveness checks,
  - fail-closed error handling,
  - reply-capability versus resource-authority separation,
  - production resolver versus test-only resolver,
  - host test references,
  - guest execution evidence (`NOT_RUN`),
  - hardware execution evidence (`NOT_RUN`),
  - manual review requirement.
- Records unsupported patterns explicitly:
  - indirect handler/descriptor dispatch,
  - unsupported case labels,
  - unresolved opcodes,
  - missing operation handlers,
  - missing expected contract files.
- Produces deterministic JSON and Markdown reports, and supports comparison of
  two inventory JSON reports.

The tool never emits `VERIFIED_SECURE` or a similar result. Static evidence does
not establish complete authorization correctness.

## Status categories

- `EVIDENCE_FOUND`: source evidence was found for that dimension.
- `UNKNOWN`: no source evidence was found; it may still be absent or use an
  unsupported pattern.
- `REVIEW_REQUIRED`: indirect, conditional, ambiguous, missing, or unsupported
  behavior needs human review.
- `BLOCKED`: contract/identity evidence could not be resolved.
- `NOT_RUN`: execution evidence (guest/hardware) was not collected.
- `DOCUMENTED_EXEMPTION`: an operation is explicitly listed as a public
  operation in `interface/contracts/ipc_authorization_policy.yaml` with an
  existing authority document under the repository. No exemptions are invented
  by the tool; the current repository does not contain this policy file.

## Usage

Run all commands from the repository root.

### Linux / WSL

```bash
# JSON report
python3 tools/verify/ipc_authorization_coverage.py report --format json

# Markdown report
python3 tools/verify/ipc_authorization_coverage.py report --format markdown

# One service only
python3 tools/verify/ipc_authorization_coverage.py report --service process_manager --format json

# Write reports to files
python3 tools/verify/ipc_authorization_coverage.py report --format json --output /tmp/ipc-report.json
python3 tools/verify/ipc_authorization_coverage.py report --format markdown --output /tmp/ipc-report.md

# Compare two reports (exit 0 = identical, 1 = differences, 2 = input error)
python3 tools/verify/ipc_authorization_coverage.py compare \
  --before /tmp/ipc-before.json --after /tmp/ipc-after.json --format markdown
```

### Windows PowerShell

```powershell
# JSON report
python tools\verify\ipc_authorization_coverage.py report --format json

# Markdown report
python tools\verify\ipc_authorization_coverage.py report --format markdown

# One service only
python tools\verify\ipc_authorization_coverage.py report --service process_manager --format json

# Write reports to files
python tools\verify\ipc_authorization_coverage.py report --format json --output $env:TEMP\ipc-report.json
python tools\verify\ipc_authorization_coverage.py report --format markdown --output $env:TEMP\ipc-report.md

# Compare two reports
python tools\verify\ipc_authorization_coverage.py compare `
  --before $env:TEMP\ipc-before.json --after $env:TEMP\ipc-after.json --format markdown
```

### Tests

Linux / WSL:

```bash
python3 -m pytest -q tools/verify/tests/test_ipc_authorization_coverage.py
```

Windows PowerShell:

```powershell
python -m pytest -q tools\verify\tests\test_ipc_authorization_coverage.py
```

The synthetic fixtures in the test suite validate tool behavior only. They are
not evidence that any real Bharat-OS service is secure.

## Report interpretation

- `registered_operation_count` counts operations found in actual dispatch
  switch/branch paths, not just declared in headers.
- `contract_only_operation_count` counts header/contract operations that were
  not found in a dispatch path. Missing contract files produce `BLOCKED` or
  `UNKNOWN` contract statuses rather than invented behavior.
- A text match, helper call, or unused authorization function is not proof that a
  dispatch path enforces authorization. Unused authorization functions are
  reported as `UNUSED_AUTHORIZATION_FUNCTION` and are not credited to operations.
- Indirect callbacks, dynamic handler dispatch, conditional authorization,
  canonical indirect resolvers, weak callbacks, ambiguous control flow, and
  unresolved opcodes are classified `REVIEW_REQUIRED` and listed in
  `unresolved_dispatch_paths` / findings.
- Public-operation exemptions require both an entry in
  `interface/contracts/ipc_authorization_policy.yaml` and an existing authority
  document under the repository that mentions the service or operation. The
  current repository has no such policy file, so no operation is exempt.
- Guest and hardware execution evidence remain `NOT_RUN`; no compiler, emulator,
  native build, or runtime test is part of this tool.

## Comparison mode

Comparison reports:

- added operations,
- removed operations,
- changed opcode assignments,
- changed authorization-call or authorization-status evidence,
- changed resolver registration evidence,
- new unresolved dispatch paths,
- changed public-operation classification.

Every difference is labelled as requiring human review. A difference is **not**
automatically classified as a confirmed security regression. Comparison is
currently opt-in; no mandatory global CI gate is added.

## Current repository baseline notes

Generated review report:
[BH-CAP-P0-004A-ipc-authorization-evidence-review.md](../reviews/BH-CAP-P0-004A-ipc-authorization-evidence-review.md)

Current baseline observations from the repository at this revision:

- All five foundational services are inventoried with their dispatch operations.
- `vm_manager_authorize` exists but is not referenced by the production dispatch
  path (`AUTHORIZATION_DESCRIPTOR_NOT_IN_DISPATCH_PATH` /
  `UNUSED_AUTHORIZATION_FUNCTION` findings).
- `namesvc` and `servicemgr` let the kernel compare capabilities
  (`ipc_same_object`, see ADR-056). The tool counts this call as evidence for the
  object type, the rights that the call names, and liveness.
- `process_manager` still credits its legacy `PM_OP_*` operations with a check.
  That check has no resolver any more, so it refuses all of them. The
  `BH_PM_OP_*_V1` operations compare the kernel-stamped sender with the owner of the
  record, which the tool does not recognise as a capability check.
- `devmgr` dispatch authorization goes through an indirect `g_authority_ops`
  callback with a `default_authorize` fallback; this is reported for manual
  review rather than treated as complete static proof.
- Indirect handler dispatch in other discovered services (for example netmgr
  style descriptor dispatch) is recorded explicitly as unsupported and
  `REVIEW_REQUIRED`.
- `interface/contracts/ipc_authorization_policy.yaml` is not present; no
  documented public-operation exemptions are claimed.

## Limitations and scope boundaries

- Static analysis only; it cannot prove runtime authorization correctness or
  negative execution behavior.
- The C parser supports common switch/case opcode dispatch, bounded helper call
  chains, simple direct/indirect call extraction, and header enum/macro
  indexing. Complex control flow, function-pointer indirection, macros that
  generate dispatch code, and unusual syntax are recorded explicitly as
  unsupported or `REVIEW_REQUIRED` instead of silently ignored.
- Evidence scanning is intentionally conservative: tokens are matched in
  authorization-related context, upstream setup code is not mixed into required
  rights, and comments are stripped before analysis.
- This work completes only the static tooling phase of BH-CAP-P0-004. Runtime
  capability enforcement and negative execution testing remain independent work
  packages.
- Scope was limited to verification tooling, tests, and documentation. No kernel,
  architecture, service implementation, capability implementation, IPC
  transport, UAPI, BIDL, syscall manifest, ADR-056, scheduler/process/thread,
  GUI, board qualification, or existing syscall coverage engine files were
  modified.
