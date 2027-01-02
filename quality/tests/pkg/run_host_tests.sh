#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Reproducible standalone GCC build and test for BH-PKG-P0-001B.
# Run from the repository root: bash quality/tests/pkg/run_host_tests.sh
set -u

ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
cd "$ROOT" || exit 1

OUT="${1:-quality/tests/build/pkg}"
FIX="$OUT/fixtures"
BIN="$OUT/bin"
mkdir -p "$FIX" "$BIN"

CFLAGS="-std=c11 -O2 -Wall -Wextra -Werror"
SHA_INC="-Icore/lib/pkg -Ithird_party/tf-psa-crypto/upstream/core -Ithird_party/tf-psa-crypto/upstream/include -Ithird_party/tf-psa-crypto/upstream/drivers/builtin/include -Ithird_party/tf-psa-crypto/upstream/extras -Ithird_party/tf-psa-crypto/upstream/platform"
SHA_CFG="-DTF_PSA_CRYPTO_USER_CONFIG_FILE=\"bh_pkg_sha256_config.h\""
INC="-Icore/lib/pkg -Icore/lib/zip -Icore/lib/deflate -Icore/lib/image -Icore/lib/text -Icore/lib/msg -Iinterface/include -Iinterface $SHA_INC"
SRC="core/lib/pkg/bh_pkg_manifest.c core/lib/pkg/bh_pkg_validate.c core/lib/zip/zip.c core/lib/deflate/deflate.c core/lib/text/bh_utf8.c core/lib/msg/crc_generic.c"

echo "== generating independent package fixtures =="
python3 quality/tests/pkg/gen_pkg_fixtures.py "$FIX" || exit 1

echo "== compiling vendored SHA-256 (standalone host path) =="
gcc -std=c11 -O2 $SHA_INC $SHA_CFG -c third_party/tf-psa-crypto/upstream/drivers/builtin/src/sha256.c -o "$BIN/sha256.o" || exit 1
gcc $CFLAGS $INC $SHA_CFG -DBH_PKG_STANDALONE_SHA256 -c core/lib/pkg/bh_pkg_sha256.c -o "$BIN/bh_pkg_sha256.o" || exit 1

echo "== standalone GCC build =="
COMMON="$BIN/sha256.o $BIN/bh_pkg_sha256.o"
for s in $SRC; do
    obj="$BIN/$(basename "$s" .c).o"
    gcc $CFLAGS $INC -c "$s" -o "$obj" || exit 1
    COMMON="$COMMON $obj"
done
gcc $CFLAGS $INC quality/tests/pkg/test_pkg_validate.c $COMMON -o "$BIN/test_pkg_validate" || exit 1
gcc $CFLAGS $INC quality/tests/pkg/bench_pkg.c $COMMON -o "$BIN/bench_pkg" || exit 1
gcc $CFLAGS $INC tools/pkg/bh_pkg_inspect.c $COMMON -o "$BIN/bh_pkg_inspect" || exit 1

FAIL=0
run_check() {
    name="$1"; shift
    echo "== $name =="
    "$@"
    rc=$?
    if [ $rc -ne 0 ]; then
        echo "FAILED: $name (exit $rc)"
        FAIL=1
    fi
}

run_check "test_pkg_validate" "$BIN/test_pkg_validate" "$FIX"

echo "== host package inspection tool =="
"$BIN/bh_pkg_inspect" "$FIX/valid/native_x86_64/package.zip" > "$BIN/inspect_valid.txt"
rc=$?
if [ $rc -ne 0 ]; then
    echo "FAILED: inspect valid package exit $rc"
    cat "$BIN/inspect_valid.txt"
    FAIL=1
else
    cat "$BIN/inspect_valid.txt"
fi
grep -q "validation: PASS" "$BIN/inspect_valid.txt" || { echo "FAILED: inspect validation PASS"; FAIL=1; }
grep -q "compatibility: COMPATIBLE" "$BIN/inspect_valid.txt" || { echo "FAILED: inspect compatible"; FAIL=1; }
grep -q "signature: ABSENT" "$BIN/inspect_valid.txt" || { echo "FAILED: inspect signature"; FAIL=1; }
grep -q "trust: UNTRUSTED" "$BIN/inspect_valid.txt" || { echo "FAILED: inspect trust"; FAIL=1; }
grep -q "integrity: VERIFIED" "$BIN/inspect_valid.txt" || { echo "FAILED: inspect integrity"; FAIL=1; }
grep -q "requested_permissions (requests only" "$BIN/inspect_valid.txt" || { echo "FAILED: inspect permissions"; FAIL=1; }

"$BIN/bh_pkg_inspect" --arch arm64 "$FIX/valid/native_x86_64/package.zip" > "$BIN/inspect_incompat.txt"
rc=$?
if [ $rc -ne 1 ] || ! grep -q "compatibility: INCOMPATIBLE" "$BIN/inspect_incompat.txt"; then
    echo "FAILED: inspect incompatible architecture"
    cat "$BIN/inspect_incompat.txt"
    FAIL=1
else
    echo "inspect incompatible arch: PASS (exit 1, explicit reason)"
fi

"$BIN/bh_pkg_inspect" --deny-permission storage "$FIX/valid/native_x86_64/package.zip" > "$BIN/inspect_perm.txt"
rc=$?
if [ $rc -ne 1 ] || ! grep -q "reasons: .*permission" "$BIN/inspect_perm.txt"; then
    echo "FAILED: inspect denied permission"
    cat "$BIN/inspect_perm.txt"
    FAIL=1
else
    echo "inspect denied permission: PASS (exit 1, explicit reason)"
fi

"$BIN/bh_pkg_inspect" "$FIX/invalid/entry_digest_mismatch.zip" > "$BIN/inspect_invalid.txt"
rc=$?
if [ $rc -ne 1 ] || ! grep -q "validation: FAIL" "$BIN/inspect_invalid.txt" || \
   ! grep -q "compatibility: NOT_EVALUATED" "$BIN/inspect_invalid.txt"; then
    echo "FAILED: inspect invalid package"
    cat "$BIN/inspect_invalid.txt"
    FAIL=1
else
    echo "inspect invalid package: PASS (exit 1, validation FAIL)"
fi

echo "== benchmark (host, $(uname -m)) =="
"$BIN/bench_pkg" "$FIX" || FAIL=1

echo "== object size (host, -O2) =="
size "$BIN/bh_pkg_manifest.o" "$BIN/bh_pkg_validate.o" "$BIN/bh_pkg_sha256.o" "$BIN/zip.o" "$BIN/deflate.o" || true

echo "== ASan + UBSan =="
SAN="-fsanitize=address,undefined -fno-sanitize-recover=all"
if gcc $SAN $CFLAGS $INC $SHA_CFG -DBH_PKG_STANDALONE_SHA256 -c core/lib/pkg/bh_pkg_sha256.c -o "$BIN/bh_pkg_sha256_san.o" 2>/dev/null; then
    gcc $SAN -std=c11 -O1 $SHA_INC $SHA_CFG -c third_party/tf-psa-crypto/upstream/drivers/builtin/src/sha256.c -o "$BIN/sha256_san.o" || exit 1
    SANCOMMON="$BIN/sha256_san.o $BIN/bh_pkg_sha256_san.o"
    for s in $SRC; do
        obj="$BIN/$(basename "$s" .c)_san.o"
        gcc $SAN $CFLAGS $INC -c "$s" -o "$obj" || exit 1
        SANCOMMON="$SANCOMMON $obj"
    done
    gcc $SAN $CFLAGS $INC quality/tests/pkg/test_pkg_validate.c $SANCOMMON -o "$BIN/test_pkg_validate_san" || exit 1
    gcc $SAN $CFLAGS $INC tools/pkg/bh_pkg_inspect.c $SANCOMMON -o "$BIN/bh_pkg_inspect_san" || exit 1
    run_check "ASan+UBSan test_pkg_validate" "$BIN/test_pkg_validate_san" "$FIX"
    run_check "ASan+UBSan inspect valid package" "$BIN/bh_pkg_inspect_san" "$FIX/valid/native_x86_64/package.zip"
else
    echo "ASan+UBSan: BLOCKED (sanitizer build unavailable)"
fi

echo "== existing ZIP and DEFLATE regression tests =="
ZOUT="$OUT/zip"
ZFIX="$ZOUT/fixtures"
ZBIN="$ZOUT/bin"
mkdir -p "$ZFIX" "$ZBIN"
python3 quality/tests/zip/gen_fixtures.py "$ZFIX" || exit 1
ZINC="-Icore/lib/zip -Icore/lib/deflate -Icore/lib/image -Icore/lib/text -Icore/lib/msg -Iinterface/include -Iinterface"
ZSRC="core/lib/zip/zip.c core/lib/deflate/deflate.c core/lib/text/bh_utf8.c core/lib/msg/crc_generic.c"
ZCFLAGS="-std=c11 -O2 -Wall -Wextra -Werror"
gcc $ZCFLAGS $ZINC quality/tests/zip/test_deflate_raw.c $ZSRC -o "$ZBIN/test_deflate_raw" || exit 1
gcc $ZCFLAGS $ZINC quality/tests/zip/test_zip_reader.c $ZSRC -o "$ZBIN/test_zip_reader" || exit 1
gcc $ZCFLAGS $ZINC quality/tests/zip/test_zip_malformed.c $ZSRC -o "$ZBIN/test_zip_malformed" || exit 1
gcc $ZCFLAGS $ZINC quality/tests/zip/test_zip_parallel.c $ZSRC -lpthread -o "$ZBIN/test_zip_parallel" || exit 1
run_check "test_deflate_raw" "$ZBIN/test_deflate_raw" "$ZFIX"
run_check "test_zip_reader" "$ZBIN/test_zip_reader" "$ZFIX"
run_check "test_zip_malformed" "$ZBIN/test_zip_malformed" "$ZFIX"
run_check "test_zip_parallel" "$ZBIN/test_zip_parallel" "$ZFIX"

if [ $FAIL -ne 0 ]; then
    echo "OVERALL: FAIL"
    exit 1
fi
echo "OVERALL: PASS"
exit 0
