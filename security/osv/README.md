# Local OSV Advisory Snapshot

This directory is the default local advisory input for
[`tools/verify/vulnerability_report.py`](../../tools/verify/vulnerability_report.py).
It contains a very small, provenance-recorded OSV JSON snapshot, not a complete
Open Source Vulnerabilities database. Do not treat a missing record here as
proof that a component has no vulnerabilities.

## Included record provenance

| Field | Value |
|---|---|
| Advisory ID | `CVE-2026-115493` |
| Local file | `security/osv/CVE-2026-115493.json` |
| Local file SHA-256 | `25a5cf05d480e583064d8c7e04d1cf3746476ab4e8818f886d34e06cea14f91e` |
| Canonical record SHA-256 | `0a5a017765637ad323db4c48bab6b43b8e9ceb90f6a53f69e99df7951e38120e` |
| OSV API endpoint | `https://api.osv.dev/v1/query` |
| OSV API query | `{"commit":"73c5da561c8e5253db7b1fb440eda86fde8d8024"}` |
| Retrieved (UTC) | `2026-12-29T19:23:20Z` |
| OSV API response SHA-256 | `62d8c5a33451da8e19cbeeb9468f447f60abf88b5ec4b8f867dce4537809cb6f` |
| Record modified (OSV) | `2026-12-20T17:28:27.405609377Z` |
| Record published (OSV) | `2026-12-03T10:25:57.420Z` |

The file is the single OSV record returned in the API response `vulns` array,
re-serialized deterministically with sorted keys. No advisory field was edited
or invented. The retrieval query matched the vendored TF-PSA-Crypto 1.2.0
revision. A same-day OSV API query for the vendored LVGL 9.5.0 commit returned
no records; that only means the queried API endpoint returned no match on that
date.

The assessment itself is strictly offline: the OSV API was used separately to
obtain this snapshot, and the vulnerability tool never performs network access.
See [the vulnerability assessment guide](../../docs/guides/vulnerability-assessment.md)
for supported schema semantics, identity policy, freshness rules, limitations,
and update workflows. Synthetic test fixtures live only in the test suite and
are never presented as Bharat-OS vulnerability evidence.
