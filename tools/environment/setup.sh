#!/usr/bin/env bash
# Prepare a Linux, WSL2, macOS or cloud-agent host for Bharat-OS.
# Package names come from toolchains.yaml; doctor.py decides whether it worked.
set -euo pipefail

usage() {
    cat <<'USAGE'
Usage: tools/environment/setup.sh [--profile NAME]... [--with-renode] [--dry-run]

  --profile NAME  Install one profile; repeatable (default: build, qemu, test, abi)
  --with-renode   Also install Renode under ~/.local/opt/renode
  --dry-run       Print the install commands without running them

Environment:
  RENODE_URL      Renode portable .tar.gz to install (https:// or file://)
USAGE
}

RENODE_URL="${RENODE_URL:-https://builds.renode.io/renode-latest.linux-portable.tar.gz}"
RENODE_DIR="$HOME/.local/opt/renode"
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
profiles=() with_renode=0 dry_run=0

while (($#)); do
    case "$1" in
        --profile) [[ $# -ge 2 ]] || { usage >&2; exit 2; }; profiles+=(--profile "$2"); shift 2 ;;
        --with-renode) with_renode=1; shift ;;
        --dry-run) dry_run=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "Unknown option: $1" >&2; usage >&2; exit 2 ;;
    esac
done

run() {
    echo "+ $*"
    ((dry_run)) || "$@"
}

doctor() { python3 "$here/doctor.py" ${profiles[@]+"${profiles[@]}"} "$@"; }

sudo=()
if [[ "$(uname -s)" != Darwin && "$(id -u)" -ne 0 ]]; then
    command -v sudo >/dev/null || { echo "[BLOCKED] root or sudo is required" >&2; exit 1; }
    sudo=(sudo)
fi

if command -v apt-get >/dev/null; then
    manager=apt
    apt_install() {
        run ${sudo[@]+"${sudo[@]}"} env DEBIAN_FRONTEND=noninteractive \
            apt-get install -y --no-install-recommends "$@"
    }
    run ${sudo[@]+"${sudo[@]}"} apt-get update -qq
    # The manifest is YAML, so Python and PyYAML have to come first.
    python3 -c 'import yaml' 2>/dev/null || apt_install python3 python3-yaml python3-pip
elif command -v brew >/dev/null; then
    manager=brew
    command -v python3 >/dev/null || run brew install python
else
    echo "[BLOCKED] No supported package manager (apt-get or brew)." >&2
    echo "Install the tools listed in $here/toolchains.yaml, then run ./nirmaan doctor." >&2
    exit 1
fi

# python3 may not be the interpreter the system packages serve (pyenv, Homebrew,
# container images), so pip fills in whatever is still not importable.
pip_install() { run python3 -m pip install --quiet "$@"; }
python3 -c 'import yaml' 2>/dev/null || pip_install pyyaml
if ! python3 -c 'import yaml' 2>/dev/null; then
    ((dry_run)) && { echo "(dry run: PyYAML is needed to list the remaining packages)"; exit 0; }
    echo "[BLOCKED] PyYAML could not be installed for $(command -v python3)" >&2
    exit 1
fi

# Assigned on its own line so that a bad --profile stops the script here.
names="$(doctor --list-packages "$manager")"
packages=()
while IFS= read -r name; do [[ -z "$name" ]] || packages+=("$name"); done <<<"$names"
if ((${#packages[@]})); then
    if [[ "$manager" == apt ]]; then apt_install "${packages[@]}"; else run brew install "${packages[@]}"; fi
fi

missing=()
while IFS= read -r name; do
    [[ -z "$name" ]] && continue
    module="$name"; [[ "$name" == pyyaml ]] && module=yaml
    python3 -c "import $module" 2>/dev/null || missing+=("$name")
done < <(doctor --list-packages pip)
if ((${#missing[@]})); then pip_install "${missing[@]}"; fi

if [[ "$manager" == brew ]]; then
    export PATH="$(brew --prefix llvm)/bin:$PATH"
    echo "Add to your shell profile: export PATH=\"$(brew --prefix llvm)/bin:\$PATH\""
fi

# The board of the ARM32 MPU targets is missing in the QEMU of older releases.
chosen=" ${profiles[*]-qemu} " # without --profile, qemu is one of the default profiles
if [[ "$manager" == apt && "$chosen" == *" qemu "* ]]; then
    dry=(); ((dry_run)) && dry=(--dry-run)
    # doctor.py reports it below if this fails; everything else works without it
    "$here/build_qemu_arm.sh" ${dry[@]+"${dry[@]}"} || echo "[BLOCKED] The ARM32 MPU targets cannot run." >&2
fi

if ((with_renode)); then
    if [[ "$manager" == brew ]]; then
        run brew install renode/tap/renode
    else
        archive="$(mktemp)"
        trap 'rm -f "$archive"' EXIT
        run curl -fL --retry 3 -o "$archive" "$RENODE_URL"
        run mkdir -p "$RENODE_DIR"
        run tar -xzf "$archive" -C "$RENODE_DIR" --strip-components=1
        export RENODE_PATH="$RENODE_DIR/renode"
        echo "Add to your shell profile: export RENODE_PATH=\"$RENODE_PATH\""
    fi
    if ((${#profiles[@]} == 0)); then
        profiles=(--profile build --profile qemu --profile test --profile abi)
    fi
    profiles+=(--profile renode)
fi

((dry_run)) && exit 0
echo
doctor
