# Artifact Integrity Validation

Tool: `tools/package/validate_artifacts.py`

This tool performs read-only, offline validation of the build-to-package artifact
pipeline. It does not build, compile, sign, publish, flash, or execute an image.

## Usage

```bash
python3 tools/package/validate_artifacts.py \
  --target-yaml delivery/targets/qemu/x86_64_desktop_headless.yaml \
  --artifact-root build/example \
  --strict
```

Options:

- `--target-yaml`: target YAML to resolve.
- `--artifact-root`: build/package artifact root (e.g. `build/example`).
- `--repo-root`: repository root (default: auto-detect).
- `--strict`: treat `BLOCKED` as failure.
- `--format json|markdown`: report format (default: json).
- `--output`: write report to file instead of stdout.

## Status values

- `PASS`: check succeeded.
- `FAIL`: check failed.
- `BLOCKED`: check could not run (missing prerequisite).
- `NOT_RUN`: check not performed offline.
- `NOT_APPLICABLE`: check does not apply to this target.

## What is validated

- Configuration: target YAML resolution, schema.
- Path safety: traversal, absolute paths, symlink escapes, empty paths, conflicting I/O, duplicate outputs.
- Transformations: unknown transforms, missing inputs, circular dependencies, ordering, boot/flash artifact provenance, canonical artifact selection.
- Artifact existence and identity: manifests, kernel ELF, boot/flash/debug artifacts, target identity (name/arch/board), recorded SHA-256/size where available.
- Boot payloads: root component, contractually required bootstrap executables, optional absence, silently skipped payloads.
- Runtime qualification: reported as `NOT_RUN`; offline validation is not proof of boot.

## Limitations

- Manifests currently do not record SHA-256 or size provenance, so stale-evidence verification is limited to identity and existence.
- No real build, cross-compiler, QEMU, or hardware execution is performed.
- Optional standalone tool; small fail-closed checks are also integrated into `tools/package/packager.py`.
