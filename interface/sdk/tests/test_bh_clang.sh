#!/usr/bin/env bash
set -euo pipefail

SDK_ROOT=$(cd "$(dirname "$0")/.." && pwd)
REPO_ROOT=$(cd "$SDK_ROOT/../.." && pwd)
BH_CLANG="$SDK_ROOT/bin/bh-clang"
TEST_WORK_DIR=$(mktemp -d)

trap 'rm -rf "$TEST_WORK_DIR"' EXIT

echo "int main() { return 0; }" > "$TEST_WORK_DIR/main.c"
echo "int foo() { return 1; }" > "$TEST_WORK_DIR/foo.c"
echo "#include <stdio.h>" > "$TEST_WORK_DIR/pre.c"

HOST_ARCH="x86_64"
HOST_TRIPLE="x86_64-unknown-linux-gnu"
case "$(uname -m)" in
    aarch64|arm64) HOST_ARCH="arm64"; HOST_TRIPLE="aarch64-unknown-linux-gnu" ;;
    riscv64) HOST_ARCH="riscv64"; HOST_TRIPLE="riscv64-unknown-linux-gnu" ;;
esac

MOCK_CC="$TEST_WORK_DIR/mock_cc"
cat << 'MOCK' > "$MOCK_CC"
#!/usr/bin/env bash
if [ "${1:-}" = "-dumpmachine" ] || [ "${1:-}" = "-print-target-triple" ]; then
    echo "${MOCK_TRIPLE:-x86_64-unknown-none-elf}"
    exit 0
fi
case "${1:-}" in
    --target=*)
        if [ "${2:-}" = "-dumpmachine" ] || [ "${2:-}" = "-print-target-triple" ]; then
            echo "${1#--target=}"
            exit 0
        fi
        ;;
esac
printf '%s\n' "$@"
MOCK
chmod +x "$MOCK_CC"

make_libs() {
    local dir="$1"
    local arch="$2"
    mkdir -p "$dir"
    python3 - "$dir" "$arch" << 'PY'
import struct, sys
from pathlib import Path
directory = Path(sys.argv[1])
arch = sys.argv[2]
class_bits, machine = {
    "x86_64": (2, 62), "arm64": (2, 183), "arm32": (1, 40),
    "riscv64": (2, 243), "riscv32": (1, 243),
}[arch]
ident = bytearray(16)
ident[:4] = b"\x7fELF"
ident[4] = class_bits
ident[5] = 1
ident[6] = 1
if class_bits == 2:
    header = struct.pack("<HHIQQQIHHHHHH", 1, machine, 1, 0, 0, 0, 0, 64, 0, 0, 64, 0, 0)
else:
    header = struct.pack("<HHIIIIIHHHHHH", 1, machine, 1, 0, 0, 0, 0, 52, 0, 0, 40, 0, 0)
payload = bytes(ident) + header
member_header = (
    b"obj.o".ljust(16, b" ") + b"0".ljust(12, b" ") + b"0".ljust(6, b" ")
    + b"0".ljust(6, b" ") + b"100644".ljust(8, b" ")
    + str(len(payload)).encode().ljust(10, b" ") + b"`\n"
)
archive = b"!<arch>\n" + member_header + payload + (b"\n" if len(payload) % 2 else b"")
for name in ("core", "process", "ipc", "device", "cap", "compute"):
    (directory / f"libbharat_{name}.a").write_bytes(archive)
PY
}

write_manifest() {
    local dir="$1"
    local arch="$2"
    local backend="$3"
    local revision
    revision=$(git -C "$REPO_ROOT" rev-parse HEAD 2>/dev/null || true)
    python3 - "$dir" "$arch" "$backend" "$revision" << 'PY'
import hashlib, json, sys
from pathlib import Path
directory = Path(sys.argv[1])
arch = sys.argv[2]
backend = sys.argv[3]
revision = sys.argv[4] or None
profiles = {
    "x86_64": ("x86_64-qemu-desktop-release", "DESKTOP"),
    "arm64": ("arm64-edge", "EDGE"),
    "riscv64": ("riscv64-edge", "EDGE"),
    "arm32": ("arm32-edge", "EDGE"),
    "riscv32": ("riscv32-edge", "EDGE"),
}
preset, profile = profiles[arch]
libraries = []
for name in ("core", "process", "ipc", "device", "cap", "compute"):
    path = directory / f"libbharat_{name}.a"
    data = path.read_bytes()
    libraries.append({"path": path.name, "size": len(data), "sha256": hashlib.sha256(data).hexdigest()})
manifest = {
    "schema_version": 2,
    "sdk_version": "0.1.0",
    "architecture": arch,
    "profile": profile,
    "build_type": "Release",
    "backend": backend,
    "source_preset": preset,
    "preset": preset,
    "source_revision": revision,
    "source_revision_status": "RECORDED" if revision else "UNAVAILABLE",
    "build_configuration": {"generator": "Ninja", "toolchain_file": "delivery/cmake/toolchains/x86_64-elf-clang.cmake", "cache_variables": {}},
    "public_headers": [],
    "libraries": sorted(libraries, key=lambda item: item["path"]),
    "abi_provenance": {"sdk_abi_version": "1", "source": "interface/sdk/include/bharat/types.h"},
    "generated_by": "quality/tests/sdk-wrapper-fixture",
}
(directory / "manifest.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8")
PY
}

HOST_BUILD="$TEST_WORK_DIR/build-host"
make_libs "$HOST_BUILD" "$HOST_ARCH"
NATIVE_BUILD="$TEST_WORK_DIR/build-native"
make_libs "$NATIVE_BUILD" "x86_64"
write_manifest "$NATIVE_BUILD" "x86_64" "NATIVE"

export TEST_WORK_DIR MOCK_TRIPLE="$HOST_TRIPLE"
export BHARAT_SDK_CC="$MOCK_CC"

echo "Test 1: Compile-only mode (-c)"
export BHARAT_SDK_BUILD_DIR="$HOST_BUILD"
out=$("$BH_CLANG" -c "$TEST_WORK_DIR/main.c")
if echo "$out" | grep -q "libbharat"; then
    echo "FAIL: Libraries linked in compile-only mode"
    exit 1
fi
if ! echo "$out" | grep -q -- "-c"; then
    echo "FAIL: Missing -c flag"
    exit 1
fi

echo "Test 2: Preprocessing (-E)"
out=$("$BH_CLANG" -E "$TEST_WORK_DIR/pre.c")
if echo "$out" | grep -q "libbharat"; then
    echo "FAIL: Libraries linked in preprocess mode"
    exit 1
fi

echo "Test 3: Multiple source files (HOST link without manifest)"
out=$("$BH_CLANG" "$TEST_WORK_DIR/main.c" "$TEST_WORK_DIR/foo.c")
if ! echo "$out" | grep -q "libbharat_core.a"; then
    echo "FAIL: Missing core library in link mode"
    exit 1
fi
if ! echo "$out" | grep -q -- "-pthread"; then
    echo "FAIL: HOST link does not include pthread"
    exit 1
fi

echo "Test 4: Paths containing spaces"
mkdir -p "$TEST_WORK_DIR/spaced dir"
echo "int main() { return 0; }" > "$TEST_WORK_DIR/spaced dir/main.c"
out=$("$BH_CLANG" -c "$TEST_WORK_DIR/spaced dir/main.c")
if ! echo "$out" | grep -q "spaced dir/main.c"; then
    echo "FAIL: Space not preserved in path"
    exit 1
fi

echo "Test 5: Unknown backend"
if "$BH_CLANG" --bh-backend=UNKNOWN >/dev/null 2>&1; then
    echo "FAIL: Did not reject unknown backend"
    exit 1
fi

echo "Test 6: Unknown architecture"
if "$BH_CLANG" --bh-backend=NATIVE --bh-arch=unknown_arch >/dev/null 2>&1; then
    echo "FAIL: Did not reject unknown architecture"
    exit 1
fi

echo "Test 7: NATIVE requires explicit compiler"
if env -u BHARAT_SDK_CC BHARAT_SDK_BUILD_DIR="$NATIVE_BUILD" "$BH_CLANG" --bh-backend=NATIVE --bh-arch=x86_64 -c "$TEST_WORK_DIR/main.c" >/dev/null 2>&1; then
    echo "FAIL: NATIVE accepted a default host compiler without explicit selection"
    exit 1
fi

echo "Test 8: Missing native runtime libs"
export BHARAT_SDK_BUILD_DIR="$TEST_WORK_DIR/missing-native"
if "$BH_CLANG" --bh-backend=NATIVE --bh-arch=x86_64 "$TEST_WORK_DIR/main.c" >/dev/null 2>&1; then
    echo "FAIL: Did not fail on missing native runtime libraries"
    exit 1
fi

echo "Test 9: Incompatible native compiler target"
export BHARAT_SDK_BUILD_DIR="$NATIVE_BUILD"
if MOCK_TRIPLE="aarch64-unknown-none-elf" "$BH_CLANG" --bh-backend=NATIVE --bh-arch=x86_64 "$TEST_WORK_DIR/main.c" >/dev/null 2>&1; then
    echo "FAIL: Did not reject incompatible compiler target"
    exit 1
fi

echo "Test 10: Native libraries need manifest provenance"
NO_MANIFEST="$TEST_WORK_DIR/no-manifest"
make_libs "$NO_MANIFEST" "x86_64"
if BHARAT_SDK_BUILD_DIR="$NO_MANIFEST" MOCK_TRIPLE="x86_64-unknown-none-elf" \
    "$BH_CLANG" --bh-backend=NATIVE --bh-arch=x86_64 "$TEST_WORK_DIR/main.c" >/dev/null 2>&1; then
    echo "FAIL: Did not fail on missing native manifest"
    exit 1
fi

echo "Test 11: HOST/NATIVE backend mismatch"
if BHARAT_SDK_BUILD_DIR="$NATIVE_BUILD" \
    "$BH_CLANG" "$TEST_WORK_DIR/main.c" >/dev/null 2>&1; then
    echo "FAIL: HOST link accepted NATIVE manifest libraries"
    exit 1
fi

echo "Test 12: Compute library requested"
out=$(BHARAT_SDK_BUILD_DIR="$HOST_BUILD" "$BH_CLANG" "$TEST_WORK_DIR/main.c" -lbharat_compute)
if ! echo "$out" | grep -q "libbharat_compute.a"; then
    echo "FAIL: Did not link compute library when requested"
    exit 1
fi

echo "Test 13: Valid NATIVE link with manifest"
out=$(BHARAT_SDK_BUILD_DIR="$NATIVE_BUILD" MOCK_TRIPLE="x86_64-unknown-none-elf" \
    "$BH_CLANG" --bh-backend=NATIVE --bh-arch=x86_64 "$TEST_WORK_DIR/main.c")
if ! echo "$out" | grep -q "libbharat_core.a"; then
    echo "FAIL: Did not link native core library"
    exit 1
fi
if echo "$out" | grep -q -- "-pthread"; then
    echo "FAIL: NATIVE link includes pthread"
    exit 1
fi

echo "Test 14: Authoritative toolchain file selection"
TOOLCHAIN_FILE="$TEST_WORK_DIR/toolchain.cmake"
cat << EOF > "$TOOLCHAIN_FILE"
set(CMAKE_C_COMPILER "$MOCK_CC")
set(CMAKE_C_COMPILER_TARGET "x86_64-unknown-none-elf")
EOF
out=$(env -u BHARAT_SDK_CC BHARAT_SDK_TOOLCHAIN="$TOOLCHAIN_FILE" BHARAT_SDK_BUILD_DIR="$NATIVE_BUILD" \
    "$BH_CLANG" --bh-backend=NATIVE --bh-arch=x86_64 "$TEST_WORK_DIR/main.c")
if ! echo "$out" | grep -q -- "--target=x86_64-unknown-none-elf"; then
    echo "FAIL: Toolchain target flag was not passed"
    exit 1
fi

echo "Test 15: Native compile-only does not require libraries"
BHARAT_SDK_BUILD_DIR="$TEST_WORK_DIR/no-native-libs" MOCK_TRIPLE="x86_64-unknown-none-elf" \
    "$BH_CLANG" --bh-backend=NATIVE --bh-arch=x86_64 -c "$TEST_WORK_DIR/main.c" >/dev/null
if [ -e "$TEST_WORK_DIR/no-native-libs" ]; then
    echo "FAIL: Compile-only mode created a build directory"
    exit 1
fi

echo "Test 16: Host compile-only does not auto-build"
BHARAT_SDK_BUILD_DIR="$TEST_WORK_DIR/no-host-libs" \
    "$BH_CLANG" -c "$TEST_WORK_DIR/main.c" >/dev/null
if [ -e "$TEST_WORK_DIR/no-host-libs" ]; then
    echo "FAIL: Host compile-only mode created a build directory"
    exit 1
fi

echo "Test 17: Missing compiler"
if BHARAT_SDK_CC="$TEST_WORK_DIR/does-not-exist" \
    "$BH_CLANG" --bh-backend=NATIVE --bh-arch=x86_64 -c "$TEST_WORK_DIR/main.c" >/dev/null 2>&1; then
    echo "FAIL: Did not fail on missing compiler"
    exit 1
fi

echo "All bh-clang tests passed!"
