#!/usr/bin/env bash
# Build qemu-system-arm for the ARM32 MPU targets, if the one on this host is too old.
# Their board, mps3-an536, exists since QEMU 9.0; Ubuntu 24.04 and Debian 12 have older ones.
# tools/run/emulator.py finds the result without a change to PATH.
set -euo pipefail

VERSION=11.2.0
SHA256=7c3ddbf7312014c25d5d90749f1f97b2a53f6685ecdae3de7b0f3b86444a836f
URL="https://codeload.github.com/qemu/qemu/tar.gz/refs/tags/v$VERSION"
BOARD=mps3-an536
DESTINATION="${BHARAT_QEMU_DIR:-$HOME/.local/opt/bharat-qemu}/bin"

usage() {
    cat <<USAGE
Usage: tools/environment/build_qemu_arm.sh [--dry-run]

Builds QEMU $VERSION for ARM32 from source (about 40 MB download, 1.5 GB of temporary space, a
few minutes) into \$BHARAT_QEMU_DIR/bin, by default ~/.local/opt/bharat-qemu/bin. Does nothing
if a qemu-system-arm with the board $BOARD is already there. The host's QEMU stays as it is.
USAGE
}

dry_run=0
case "${1:-}" in
    "") ;;
    --dry-run) dry_run=1 ;;
    -h|--help) usage; exit 0 ;;
    *) usage >&2; exit 2 ;;
esac

has_board() { "$1" -machine help 2>/dev/null | grep -q "^$BOARD "; }

for emulator in "$(command -v qemu-system-arm || true)" "$DESTINATION/qemu-system-arm"; do
    if [[ -x "$emulator" ]] && has_board "$emulator"; then
        echo "$emulator has the board $BOARD"
        exit 0
    fi
done

if ! command -v apt-get >/dev/null; then
    echo "[BLOCKED] No QEMU with the board $BOARD. Install QEMU 9.0 or later." >&2
    exit 1
fi

run() {
    echo "+ $*"
    ((dry_run)) || "$@"
}
sudo=()
[[ "$(id -u)" -eq 0 ]] || sudo=(sudo)
run ${sudo[@]+"${sudo[@]}"} env DEBIAN_FRONTEND=noninteractive apt-get install -y \
    --no-install-recommends build-essential ca-certificates curl flex bison git libglib2.0-dev \
    libpixman-1-dev ninja-build pkg-config python3-venv

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
run curl -fsSL --retry 3 -o "$work/qemu.tar.gz" "$URL"
if ((dry_run)); then
    echo "(dry run: would check the archive, build it and install into $DESTINATION)"
    exit 0
fi
echo "$SHA256  $work/qemu.tar.gz" | sha256sum --check --quiet
mkdir -p "$work/source" "$work/build" "$DESTINATION"
tar -xzf "$work/qemu.tar.gz" -C "$work/source" --strip-components=1
cd "$work/build"
if ! { "$work/source/configure" --target-list=arm-softmmu --without-default-features --enable-tcg \
           --enable-system --enable-pixman --enable-fdt=internal --enable-download --disable-werror &&
       ninja qemu-system-arm; } > "$work/build.log" 2>&1; then
    tail -n 40 "$work/build.log" >&2
    echo "[BLOCKED] QEMU $VERSION could not be built." >&2
    exit 1
fi
has_board "$work/build/qemu-system-arm"
# Under its final name only once it is complete
install -s -m 755 qemu-system-arm "$DESTINATION/qemu-system-arm.new"
mv "$DESTINATION/qemu-system-arm.new" "$DESTINATION/qemu-system-arm"
echo "Built $DESTINATION/qemu-system-arm"
