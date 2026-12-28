#!/usr/bin/env bash
# Acquire bootable Ubuntu/Debian Linux kernel images (vmlinuz-<arch>) for
# tools/bench/run_arch_comparison.py without modifying the host /boot partition.
#
# Records exact kernel package versions and SHA256 hashes in <output-dir>/manifest.json.
# Missing packages or unreachable mirrors are recorded as BLOCKED (never falsified).
set -euo pipefail

usage() {
    cat <<'USAGE'
Usage: tools/bench/prepare_linux_kernels.sh [--arch ARCH]... [--all] [--output-dir DIR] [--strict]

  --arch ARCH       Architecture to fetch: x86_64, arm64, riscv64, arm32 (repeatable)
  --all             Fetch all 4 Linux-supported architectures (default if --arch omitted)
  --output-dir DIR  Output directory for vmlinuz-<arch> and manifest.json
                    (default: build/linux-kernels)
  --strict          Exit non-zero if any requested kernel could not be fetched
USAGE
}

OUTPUT_DIR="build/linux-kernels"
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

mkdir -p "$OUTPUT_DIR"
MANIFEST_PATH="$OUTPUT_DIR/manifest.json"
TMP_ROOT="$(mktemp -d)"
trap 'rm -rf "$TMP_ROOT"' EXIT

record_manifest() {
    python3 - "$MANIFEST_PATH" "$1" "$2" "$3" "$4" "$5" "$6" <<'PY'
import json, pathlib, sys
manifest_path = pathlib.Path(sys.argv[1])
arch, kernel_file, pkg, version, sha256, status = sys.argv[2:8]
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
    "status": status,
}
manifest_path.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")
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

fetch_from_apt_deb() {
    local arch="$1"
    local dpkg_arch="$2"
    local meta_pkg="$3"
    local out_file="$OUTPUT_DIR/vmlinuz-$arch"
    local work="$TMP_ROOT/$arch"
    mkdir -p "$work"

    # Build an isolated apt state so we never alter host /etc/apt/sources.list
    local apt_dir="$work/apt"
    mkdir -p "$apt_dir/lists/partial" "$apt_dir/cache/archives/partial" "$apt_dir/etc"
    touch "$apt_dir/status"

    local suite="${CODENAME:-noble}"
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
        echo "[$arch] BLOCKED: apt-get update failed for $dpkg_arch ($suite)" >&2
        record_manifest "$arch" "vmlinuz-$arch" "$meta_pkg" "-" "-" "BLOCKED: apt index unavailable for $dpkg_arch ($suite)"
        return 1
    fi

    # Resolve the actual linux-image-unsigned-* or linux-image-* dependency from the meta package
    local image_pkg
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

    echo "[$arch] Downloading $image_pkg ($dpkg_arch)..."
    if ! (cd "$work" && apt-get "${apt_opts[@]}" download "$image_pkg" >/dev/null 2>&1); then
        echo "[$arch] BLOCKED: could not download $image_pkg for $dpkg_arch" >&2
        record_manifest "$arch" "vmlinuz-$arch" "$image_pkg" "-" "-" "BLOCKED: failed to download $image_pkg"
        return 1
    fi

    local deb
    deb="$(find "$work" -maxdepth 1 -name '*.deb' | head -n 1)"
    if [[ -z "$deb" ]]; then
        echo "[$arch] BLOCKED: no .deb downloaded for $image_pkg" >&2
        record_manifest "$arch" "vmlinuz-$arch" "$image_pkg" "-" "-" "BLOCKED: no .deb found"
        return 1
    fi

    local pkg_ver
    pkg_ver="$(dpkg-deb -f "$deb" Version 2>/dev/null || echo unknown)"
    mkdir -p "$work/extract"
    dpkg-deb -x "$deb" "$work/extract"

    local vmlinuz
    vmlinuz="$(find "$work/extract" -type f \( -name 'vmlinuz*' -o -name 'vmlinux*' -o -name 'zImage*' \) 2>/dev/null | head -n 1 || true)"
    if [[ -z "$vmlinuz" && "$image_pkg" == linux-image-* && "$image_pkg" != linux-image-unsigned-* ]]; then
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
        echo "[$arch] BLOCKED: no vmlinuz/zImage inside $image_pkg" >&2
        record_manifest "$arch" "vmlinuz-$arch" "$image_pkg" "$pkg_ver" "-" "BLOCKED: no vmlinuz in package"
        return 1
    fi

    cp "$vmlinuz" "$out_file"
    chmod 0644 "$out_file"
    local sha
    sha="$(sha256sum "$out_file" | awk '{print $1}')"
    echo "[$arch] Ready: $out_file ($image_pkg $pkg_ver)"
    record_manifest "$arch" "vmlinuz-$arch" "$image_pkg" "$pkg_ver" "$sha" "OK"
    return 0
}

failures=0
for arch in "${ARCHS[@]}"; do
    out_file="$OUTPUT_DIR/vmlinuz-$arch"
    if [[ -s "$out_file" ]]; then
        sha="$(sha256sum "$out_file" | awk '{print $1}')"
        echo "[$arch] Using existing $out_file"
        record_manifest "$arch" "vmlinuz-$arch" "preexisting" "local" "$sha" "OK"
        continue
    fi

    case "$arch" in
        x86_64)
            fetch_from_apt_deb "x86_64" "amd64" "linux-image-virtual" \
                || fetch_from_apt_deb "x86_64" "amd64" "linux-image-generic" \
                || failures=$((failures + 1))
            ;;
        arm64)
            fetch_from_apt_deb "arm64" "arm64" "linux-image-virtual" \
                || fetch_from_apt_deb "arm64" "arm64" "linux-image-generic" \
                || failures=$((failures + 1))
            ;;
        riscv64)
            fetch_from_apt_deb "riscv64" "riscv64" "linux-image-generic" \
                || failures=$((failures + 1))
            ;;
        arm32)
            fetch_from_apt_deb "arm32" "armhf" "linux-image-generic-lpae" \
                || fetch_from_apt_deb "arm32" "armhf" "linux-image-generic" \
                || failures=$((failures + 1))
            ;;
        *)
            echo "[$arch] UNSUPPORTED: no standard Ubuntu Linux kernel package for $arch (use RTOS or custom kernel)" >&2
            record_manifest "$arch" "vmlinuz-$arch" "-" "-" "-" "UNSUPPORTED"
            ;;
    esac
done

echo "Kernel manifest written to $MANIFEST_PATH"
if ((STRICT && failures > 0)); then
    exit 1
fi
exit 0
