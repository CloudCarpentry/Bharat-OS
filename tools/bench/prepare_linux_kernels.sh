#!/usr/bin/env bash
# Acquire bootable Linux kernel images (vmlinuz-<arch>) for
# tools/bench/run_arch_comparison.py without modifying the host /boot partition.
#
# Records exact kernel package versions, bootable image formats and SHA256 hashes in
# <output-dir>/manifest.json.  Compressed or wrapped images (for example gzip
# vmlinuz-arm64) are normalized to the raw bootable format that QEMU -kernel needs.
# Missing packages, incompatible formats or unreachable mirrors are recorded as
# BLOCKED_IMAGE (never falsified).
set -euo pipefail

usage() {
    cat <<'USAGE'
Usage: tools/bench/prepare_linux_kernels.sh [--arch ARCH]... [--all] [--output-dir DIR]
                                             [--spec FILE] [--strict]

  --arch ARCH       Architecture to fetch: x86_64, arm64, riscv64, arm32 (repeatable)
  --all             Fetch all 4 Linux-supported architectures (default if --arch omitted)
  --output-dir DIR  Output directory for vmlinuz-<arch> and manifest.json
                    (default: build/linux-kernels)
  --spec FILE       Pinned reference kernel JSON specification.  When given, only the
                    listed package versions are fetched; a missing pin is BLOCKED_IMAGE.
  --strict          Exit non-zero if any requested kernel could not be fetched
USAGE
}

OUTPUT_DIR="build/linux-kernels"
SPEC=""
STRICT=0
ARCHS=()

while (($#)); do
    case "$1" in
        --arch)
            [[ $# -ge 2 ]] || { usage >&2; exit 2; }
            ARCHS+=("$2")
            shift 2
            ;;
        --all)
            ARCHS=(x86_64 arm64 riscv64 arm32)
            shift
            ;;
        --output-dir)
            [[ $# -ge 2 ]] || { usage >&2; exit 2; }
            OUTPUT_DIR="$2"
            shift 2
            ;;
        --spec)
            [[ $# -ge 2 ]] || { usage >&2; exit 2; }
            SPEC="$2"
            shift 2
            ;;
        --strict)
            STRICT=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "Unknown option: $1" >&2
            usage >&2
            exit 2
            ;;
    esac
done

if ((${#ARCHS[@]} == 0)); then
    ARCHS=(x86_64 arm64 riscv64 arm32)
fi

if [[ -n "$SPEC" && ! -f "$SPEC" ]]; then
    echo "Missing pinned reference kernel specification: $SPEC" >&2
    exit 2
fi

mkdir -p "$OUTPUT_DIR"
MANIFEST_PATH="$OUTPUT_DIR/manifest.json"
TMP_ROOT="$(mktemp -d)"
trap 'rm -rf "$TMP_ROOT"' EXIT
NORMALIZER="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)/tools/bench/linux_kernel_image.py"

record_manifest() {
    python3 - "$MANIFEST_PATH" "$1" "$2" "$3" "$4" "$5" "$6" "$7" "$8" "$9" <<'PY'
import json, pathlib, sys
manifest_path = pathlib.Path(sys.argv[1])
arch, kernel_file, pkg, version, sha256, status = sys.argv[2:8]
source_sha256 = sys.argv[8] if len(sys.argv) > 8 else "-"
fmt = sys.argv[9] if len(sys.argv) > 9 else "unknown"
image_version = sys.argv[10] if len(sys.argv) > 10 else "-"
data = {}
if manifest_path.is_file():
    try:
        data = json.loads(manifest_path.read_text(encoding="utf-8"))
    except Exception:
        data = {}
data[arch] = {
    "kernel_file": kernel_file,
    "package": pkg,
    "version": version,
    "sha256": sha256,
    "source_sha256": source_sha256,
    "format": fmt,
    "image_version": image_version,
    "status": status,
}
manifest_path.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")
PY
}

spec_field() {
    local arch="$1" field="$2"
    [[ -n "$SPEC" ]] || return 0
    python3 - "$SPEC" "$arch" "$field" <<'PY'
import json, pathlib, sys
path = pathlib.Path(sys.argv[1])
arch, field = sys.argv[2], sys.argv[3]
try:
    data = json.loads(path.read_text(encoding="utf-8"))
except Exception:
    raise SystemExit(0)
entry = data.get("kernels", {}).get(arch, {})
value = entry.get(field)
if value is None:
    raise SystemExit(0)
print(value)
PY
}

# Detect Ubuntu codename for ports.ubuntu.com cross-arch kernel lookup
CODENAME=""
if [[ -r /etc/os-release ]]; then
    # shellcheck disable=SC1091
    source /etc/os-release
    CODENAME="${VERSION_CODENAME:-}"
fi
HOST_DPKG_ARCH="$(dpkg --print-architecture 2>/dev/null || echo amd64)"

normalize_kernel() {
    local arch="$1" input="$2" output="$3"
    local result_file="$TMP_ROOT/normalize-$arch.json"
    if python3 "$NORMALIZER" normalize --arch "$arch" --input "$input" --output "$output" >"$result_file" 2>/dev/null; then
        return 0
    fi
    return 1
}

json_field() {
    python3 - "$1" "$2" <<'PY'
import json, pathlib, sys
try:
    data = json.loads(pathlib.Path(sys.argv[1]).read_text(encoding="utf-8"))
except Exception:
    raise SystemExit(0)
value = data.get(sys.argv[2])
if value is not None:
    print(value)
PY
}

fetch_from_apt_deb() {
    local arch="$1"
    local dpkg_arch="$2"
    local meta_pkg="$3"
    local out_file="$OUTPUT_DIR/vmlinuz-$arch"
    local work="$TMP_ROOT/$arch-$meta_pkg"
    mkdir -p "$work"

    local suite pinned_version pinned_pkg source_sha pinned_sha
    suite="$(spec_field "$arch" suite)"
    suite="${suite:-${CODENAME:-noble}}"
    pinned_version="$(spec_field "$arch" version)"
    pinned_pkg="$(spec_field "$arch" package)"
    source_sha="$(spec_field "$arch" source_sha256)"
    pinned_sha="$(spec_field "$arch" sha256)"
    if [[ -n "$pinned_pkg" ]]; then
        meta_pkg="$pinned_pkg"
    fi
    if [[ -n "$SPEC" && -z "$pinned_version" ]]; then
        echo "[$arch] BLOCKED_IMAGE: pinned reference spec has no kernel version for $arch" >&2
        record_manifest "$arch" "vmlinuz-$arch" "$meta_pkg" "-" "-" "BLOCKED_IMAGE: no pinned version in spec" "-" "unknown" "-"
        return 1
    fi

    # Build an isolated apt state so we never alter host /etc/apt/sources.list
    local apt_dir="$work/apt"
    mkdir -p "$apt_dir/lists/partial" "$apt_dir/cache/archives/partial" "$apt_dir/etc"
    touch "$apt_dir/status"

    if [[ "$dpkg_arch" == "$HOST_DPKG_ARCH" ]]; then
        cat > "$apt_dir/sources.list" <<EOF
deb [arch=$dpkg_arch] http://archive.ubuntu.com/ubuntu $suite main restricted universe
deb [arch=$dpkg_arch] http://archive.ubuntu.com/ubuntu $suite-updates main restricted universe
EOF
    else
        cat > "$apt_dir/sources.list" <<EOF
deb [arch=$dpkg_arch] http://ports.ubuntu.com/ubuntu-ports $suite main restricted universe
deb [arch=$dpkg_arch] http://ports.ubuntu.com/ubuntu-ports $suite-updates main restricted universe
EOF
    fi

    local apt_opts=(
        -o "APT::Architecture=$dpkg_arch"
        -o "Dir::Etc::sourcelist=$apt_dir/sources.list"
        -o "Dir::Etc::sourceparts=-"
        -o "Dir::State::lists=$apt_dir/lists"
        -o "Dir::State::status=$apt_dir/status"
        -o "Dir::Cache::archives=$apt_dir/cache/archives"
    )

    echo "[$arch] Updating apt index for $dpkg_arch ($suite)..."
    if ! apt-get "${apt_opts[@]}" update -qq >/dev/null 2>&1; then
        echo "[$arch] BLOCKED_IMAGE: apt-get update failed for $dpkg_arch ($suite)" >&2
        record_manifest "$arch" "vmlinuz-$arch" "$meta_pkg" "-" "-" "BLOCKED_IMAGE: apt index unavailable for $dpkg_arch ($suite)" "-" "unknown" "-"
        return 1
    fi

    local image_pkg="$meta_pkg"
    if [[ -n "$pinned_version" ]]; then
        echo "[$arch] Pinned kernel: $image_pkg=$pinned_version ($suite)"
    else
        # Resolve the actual linux-image-unsigned-* or linux-image-* dependency from the meta package
        image_pkg="$(apt-cache "${apt_opts[@]}" depends "$meta_pkg" 2>/dev/null \
            | awk '/Depends: linux-image-/{print $2; exit}')"
        if [[ -z "$image_pkg" ]]; then
            image_pkg="$meta_pkg"
        fi
        # Prefer linux-image-unsigned-* if available because linux-image-* is often a meta/signed wrapper
        local unsigned_pkg
        unsigned_pkg="$(apt-cache "${apt_opts[@]}" depends "$image_pkg" 2>/dev/null \
            | awk '/Depends: linux-image-unsigned-/{print $2; exit}')"
        if [[ -n "$unsigned_pkg" ]]; then
            image_pkg="$unsigned_pkg"
        fi
    fi

    local download_spec="$image_pkg"
    if [[ -n "$pinned_version" ]]; then
        download_spec="$image_pkg=$pinned_version"
    fi
    echo "[$arch] Downloading $download_spec ($dpkg_arch)..."
    if ! (cd "$work" && apt-get "${apt_opts[@]}" download "$download_spec" >/dev/null 2>&1); then
        echo "[$arch] BLOCKED_IMAGE: could not download $download_spec for $dpkg_arch" >&2
        record_manifest "$arch" "vmlinuz-$arch" "$image_pkg" "${pinned_version:--}" "-" "BLOCKED_IMAGE: failed to download $download_spec" "-" "unknown" "-"
        return 1
    fi

    local deb
    deb="$(find "$work" -maxdepth 1 -name '*.deb' | head -n 1)"
    if [[ -z "$deb" ]]; then
        echo "[$arch] BLOCKED_IMAGE: no .deb downloaded for $download_spec" >&2
        record_manifest "$arch" "vmlinuz-$arch" "$image_pkg" "${pinned_version:--}" "-" "BLOCKED_IMAGE: no .deb found" "-" "unknown" "-"
        return 1
    fi

    local pkg_ver
    pkg_ver="$(dpkg-deb -f "$deb" Version 2>/dev/null || echo unknown)"
    mkdir -p "$work/extract"
    dpkg-deb -x "$deb" "$work/extract"

    local vmlinuz
    vmlinuz="$(find "$work/extract" -type f \( -name 'vmlinuz*' -o -name 'vmlinux*' -o -name 'zImage*' \) 2>/dev/null | head -n 1 || true)"
    if [[ -z "$vmlinuz" && "$image_pkg" == linux-image-* && "$image_pkg" != linux-image-unsigned-* && -z "$pinned_version" ]]; then
        local fallback_unsigned="linux-image-unsigned-${image_pkg#linux-image-}"
        echo "[$arch] No kernel binary in $image_pkg; trying $fallback_unsigned..."
        rm -rf "$work/extract" "$work"/*.deb
        if (cd "$work" && apt-get "${apt_opts[@]}" download "$fallback_unsigned" >/dev/null 2>&1); then
            deb="$(find "$work" -maxdepth 1 -name '*.deb' | head -n 1)"
            if [[ -n "$deb" ]]; then
                image_pkg="$fallback_unsigned"
                pkg_ver="$(dpkg-deb -f "$deb" Version 2>/dev/null || echo unknown)"
                mkdir -p "$work/extract"
                dpkg-deb -x "$deb" "$work/extract"
                vmlinuz="$(find "$work/extract" -type f \( -name 'vmlinuz*' -o -name 'vmlinux*' -o -name 'zImage*' \) 2>/dev/null | head -n 1 || true)"
            fi
        fi
    fi
    if [[ -z "$vmlinuz" ]]; then
        echo "[$arch] BLOCKED_IMAGE: no vmlinuz/zImage inside $image_pkg" >&2
        record_manifest "$arch" "vmlinuz-$arch" "$image_pkg" "$pkg_ver" "-" "BLOCKED_IMAGE: no vmlinuz in package" "-" "unknown" "-"
        return 1
    fi

    local source_sha_actual
    source_sha_actual="$(sha256sum "$vmlinuz" | awk '{print $1}')"
    if [[ -n "$source_sha" && "$source_sha_actual" != "$source_sha" ]]; then
        echo "[$arch] BLOCKED_IMAGE: source kernel hash mismatch for $image_pkg $pkg_ver (expected $source_sha, got $source_sha_actual)" >&2
        record_manifest "$arch" "vmlinuz-$arch" "$image_pkg" "$pkg_ver" "-" "BLOCKED_IMAGE: source sha256 mismatch" "$source_sha_actual" "unknown" "-"
        return 1
    fi

    local normalized="$work/vmlinuz-$arch.bootable"
    local result_file="$TMP_ROOT/normalize-$arch.json"
    if ! python3 "$NORMALIZER" normalize --arch "$arch" --input "$vmlinuz" --output "$normalized" >"$result_file" 2>/dev/null; then
        local detail
        detail="$(json_field "$result_file" detail)"
        echo "[$arch] BLOCKED_IMAGE: ${detail:-could not normalize kernel image format}" >&2
        record_manifest "$arch" "vmlinuz-$arch" "$image_pkg" "$pkg_ver" "-" "BLOCKED_IMAGE: ${detail:-incompatible kernel image format}" "$source_sha_actual" "unknown" "-"
        return 1
    fi
    local fmt image_version sha
    fmt="$(json_field "$result_file" format)"
    image_version="$(json_field "$result_file" version)"
    cp "$normalized" "$out_file"
    chmod 0644 "$out_file"
    sha="$(sha256sum "$out_file" | awk '{print $1}')"
    if [[ -n "$pinned_sha" && "$sha" != "$pinned_sha" ]]; then
        echo "[$arch] BLOCKED_IMAGE: normalized kernel hash mismatch for $image_pkg $pkg_ver (expected $pinned_sha, got $sha)" >&2
        record_manifest "$arch" "vmlinuz-$arch" "$image_pkg" "$pkg_ver" "$sha" "BLOCKED_IMAGE: normalized sha256 mismatch" "$source_sha_actual" "${fmt:-unknown}" "${image_version:--}"
        return 1
    fi
    echo "[$arch] Ready: $out_file ($image_pkg $pkg_ver, format $fmt)"
    record_manifest "$arch" "vmlinuz-$arch" "$image_pkg" "$pkg_ver" "$sha" "OK" "$source_sha_actual" "${fmt:-unknown}" "${image_version:--}"
    return 0
}

failures=0
for arch in "${ARCHS[@]}"; do
    out_file="$OUTPUT_DIR/vmlinuz-$arch"
    if [[ -s "$out_file" ]]; then
        result_file="$TMP_ROOT/validate-$arch.json"
        existing_ok=0
        if python3 "$NORMALIZER" validate --arch "$arch" --input "$out_file" >"$result_file" 2>/dev/null; then
            existing_ok=1
        else
            # Existing output may be an older compressed image. Normalize it in place.
            normalized="$TMP_ROOT/existing-$arch.bootable"
            result_file="$TMP_ROOT/normalize-existing-$arch.json"
            if python3 "$NORMALIZER" normalize --arch "$arch" --input "$out_file" --output "$normalized" >"$result_file" 2>/dev/null; then
                cp "$normalized" "$out_file"
                chmod 0644 "$out_file"
                echo "[$arch] Normalized existing $out_file to format $(json_field "$result_file" format)"
                existing_ok=1
            fi
        fi
        if ((existing_ok)); then
            sha="$(sha256sum "$out_file" | awk '{print $1}')"
            fmt="$(json_field "$result_file" format)"
            image_version="$(json_field "$result_file" version)"
            if [[ -n "$SPEC" ]]; then
                pinned_sha="$(spec_field "$arch" sha256)"
                pinned_version="$(spec_field "$arch" version)"
                pinned_pkg="$(spec_field "$arch" package)"
                if [[ -z "$pinned_version" ]]; then
                    echo "[$arch] BLOCKED_IMAGE: pinned reference spec has no kernel version for $arch" >&2
                    record_manifest "$arch" "vmlinuz-$arch" "preexisting" "local" "$sha" "BLOCKED_IMAGE: no pinned version in spec" "$sha" "${fmt:-unknown}" "${image_version:--}"
                    failures=$((failures + 1))
                    continue
                fi
                if [[ -n "$pinned_sha" && "$sha" != "$pinned_sha" ]]; then
                    echo "[$arch] BLOCKED_IMAGE: existing $out_file does not match pinned reference kernel sha256" >&2
                    record_manifest "$arch" "vmlinuz-$arch" "${pinned_pkg:-preexisting}" "${pinned_version:-local}" "$sha" "BLOCKED_IMAGE: existing image sha256 does not match pinned spec" "$sha" "${fmt:-unknown}" "${image_version:--}"
                    failures=$((failures + 1))
                    continue
                fi
                echo "[$arch] Using existing $out_file (matches pinned reference $pinned_version)"
                record_manifest "$arch" "vmlinuz-$arch" "${pinned_pkg:-preexisting}" "$pinned_version" "$sha" "OK" "$sha" "${fmt:-unknown}" "${image_version:--}"
                continue
            fi
            echo "[$arch] Using existing $out_file"
            record_manifest "$arch" "vmlinuz-$arch" "preexisting" "local" "$sha" "OK" "$sha" "${fmt:-unknown}" "${image_version:--}"
            continue
        fi
        detail="$(json_field "$result_file" detail)"
        echo "[$arch] BLOCKED_IMAGE: existing $out_file is not a valid $arch kernel image: ${detail:-unknown format}" >&2
        record_manifest "$arch" "vmlinuz-$arch" "preexisting" "local" "-" "BLOCKED_IMAGE: existing image invalid: ${detail:-unknown format}" "-" "unknown" "-"
        failures=$((failures + 1))
        continue
    fi

    if [[ -n "$SPEC" ]]; then
        case "$arch" in
            x86_64) dpkg_arch="amd64" ;;
            arm64) dpkg_arch="arm64" ;;
            riscv64) dpkg_arch="riscv64" ;;
            arm32) dpkg_arch="armhf" ;;
            *) dpkg_arch="" ;;
        esac
        if [[ -z "$dpkg_arch" ]]; then
            echo "[$arch] UNSUPPORTED: no standard Ubuntu Linux kernel package for $arch" >&2
            record_manifest "$arch" "vmlinuz-$arch" "-" "-" "-" "UNSUPPORTED" "-" "unknown" "-"
        elif ! fetch_from_apt_deb "$arch" "$dpkg_arch" "pinned" ; then
            failures=$((failures + 1))
        fi
    else
        case "$arch" in
            x86_64)
                fetch_from_apt_deb "$arch" "amd64" "linux-image-virtual" \
                    || fetch_from_apt_deb "$arch" "amd64" "linux-image-generic" \
                    || failures=$((failures + 1))
                ;;
            arm64)
                fetch_from_apt_deb "$arch" "arm64" "linux-image-virtual" \
                    || fetch_from_apt_deb "$arch" "arm64" "linux-image-generic" \
                    || failures=$((failures + 1))
                ;;
            riscv64)
                fetch_from_apt_deb "$arch" "riscv64" "linux-image-generic" \
                    || failures=$((failures + 1))
                ;;
            arm32)
                fetch_from_apt_deb "$arch" "armhf" "linux-image-generic-lpae" \
                    || fetch_from_apt_deb "$arch" "armhf" "linux-image-generic" \
                    || failures=$((failures + 1))
                ;;
            *)
                echo "[$arch] UNSUPPORTED: no standard Ubuntu Linux kernel package for $arch (use RTOS or custom kernel)" >&2
                record_manifest "$arch" "vmlinuz-$arch" "-" "-" "-" "UNSUPPORTED" "-" "unknown" "-"
                ;;
        esac
    fi
done

echo "Kernel manifest written to $MANIFEST_PATH"
if ((STRICT && failures > 0)); then
    exit 1
fi
exit 0
