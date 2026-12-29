# Local Patches

The vendored TF-PSA-Crypto 1.2.0 source tree has one structured local patch
record in `SOURCE.json`.

| Patch ID | Purpose | Modified files |
|---|---|---|
| `TF-PSA-LOCAL-001` | Trailing whitespace removal and final blank-line normalization introduced while vendoring. No non-whitespace tokens changed. | 14 files listed in `SOURCE.json` |

No standalone patch files exist, so no patch-file checksums apply. The change
is local and has not been submitted upstream.

## Excluded files

The following upstream directories are excluded from the vendored tree and are
declared in `SOURCE.json`:

- `programs/**`
- `scripts/**`
- `tests/**`

The upstream tree has 625 regular files; the vendored tree has 315 files under
`upstream/`, with 301 identical to the v1.2.0 release archive, 14 modified
whitespace-only, none added, and 310 excluded.

## Generated files

No generated files were added to the vendored tree. The upstream tree already
contains generated files and they are compared as part of the release archive.

## Upstream reference

- Release: TF-PSA-Crypto 1.2.0, tag `v1.2.0`
- Tag commit: `73c5da561c8e5253db7b1fb440eda86fde8d8024`
- Release archive: `https://github.com/Mbed-TLS/TF-PSA-Crypto/archive/refs/tags/v1.2.0.tar.gz`
- Archive SHA-256: `5aa1b0f75a2508d5e68368be65f8c194deec7cf148134c24f38b61e2db270808`
