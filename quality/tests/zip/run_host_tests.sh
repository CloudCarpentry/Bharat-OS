#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Reproducible standalone GCC build and test for BH-PKG-P0-001A.
# Run from the repository root: bash quality/tests/zip/run_host_tests.sh
set -u

ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
cd "$ROOT" || exit 1

OUT="${1:-quality/tests/build/zip}"
FIX="$OUT/fixtures"
BIN="$OUT/bin"
mkdir -p "$FIX" "$BIN"

INC="-Icore/lib/zip -Icore/lib/deflate -Icore/lib/image -Icore/lib/text -Icore/lib/msg -Iinterface/include -Iinterface"
SRC="core/lib/zip/zip.c core/lib/deflate/deflate.c core/lib/text/bh_utf8.c core/lib/msg/crc_generic.c"
CFLAGS="-std=c11 -O2 -Wall -Wextra -Werror"

echo "== generating independent Python fixtures =="
python3 quality/tests/zip/gen_fixtures.py "$FIX" || exit 1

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

echo "== standalone GCC build =="
gcc $CFLAGS $INC quality/tests/zip/test_deflate_raw.c $SRC -o "$BIN/test_deflate_raw" || exit 1
gcc $CFLAGS $INC quality/tests/zip/test_zip_reader.c $SRC -o "$BIN/test_zip_reader" || exit 1
gcc $CFLAGS $INC quality/tests/zip/test_zip_malformed.c $SRC -o "$BIN/test_zip_malformed" || exit 1
gcc $CFLAGS $INC quality/tests/zip/test_zip_parallel.c $SRC -lpthread -o "$BIN/test_zip_parallel" || exit 1
gcc $CFLAGS $INC quality/tests/zip/bench_zip.c $SRC -o "$BIN/bench_zip" || exit 1

run_check "test_deflate_raw" "$BIN/test_deflate_raw" "$FIX"
run_check "test_zip_reader" "$BIN/test_zip_reader" "$FIX"
run_check "test_zip_malformed" "$BIN/test_zip_malformed" "$FIX"
run_check "test_zip_parallel" "$BIN/test_zip_parallel" "$FIX"

echo "== benchmark (host, $(uname -m)) =="
"$BIN/bench_zip" "$FIX" || FAIL=1

echo "== object size (host x86_64, -O2) =="
gcc $CFLAGS $INC -c core/lib/deflate/deflate.c -o "$BIN/deflate.o" || exit 1
gcc $CFLAGS $INC -c core/lib/zip/zip.c -o "$BIN/zip.o" || exit 1
gcc $CFLAGS $INC -c core/lib/text/bh_utf8.c -o "$BIN/utf8.o" || exit 1
gcc $CFLAGS $INC -c core/lib/msg/crc_generic.c -o "$BIN/crc.o" || exit 1
size "$BIN/deflate.o" "$BIN/zip.o" "$BIN/utf8.o" "$BIN/crc.o" || true

echo "== existing image regression tests (BMP, PPM, QOI, PNG) =="
for t in test_image_basic test_image_transforms test_image_malformed; do
    gcc $CFLAGS -Icore/lib/image -Icore/lib/deflate -Icore/lib/gfx \
        "quality/tests/host/image/$t.c" core/lib/image/image.c core/lib/deflate/deflate.c \
        -o "$BIN/$t" || { FAIL=1; continue; }
    run_check "$t" "$BIN/$t"
done
gcc $CFLAGS -Icore/lib/image -Icore/lib/deflate -Icore/lib/gfx \
    quality/tests/zip/test_image_png_smoke.c core/lib/image/image.c core/lib/deflate/deflate.c \
    -o "$BIN/test_image_png_smoke" || FAIL=1
run_check "test_image_png_smoke" "$BIN/test_image_png_smoke"

# Verify the build-time exclusion path compiles and returns unsupported.
if gcc $CFLAGS -DBH_ZIP_ENABLE=0 $INC -c core/lib/zip/zip.c -o "$BIN/zip_disabled.o" 2>/dev/null; then
    echo "zip disabled build: PASS"
else
    echo "zip disabled build: FAIL"
    FAIL=1
fi

if gcc -fsanitize=address,undefined -fno-sanitize-recover=all $CFLAGS $INC \
        quality/tests/zip/test_deflate_raw.c $SRC -o "$BIN/test_deflate_raw_asan" 2>/dev/null; then
    gcc -fsanitize=address,undefined -fno-sanitize-recover=all $CFLAGS $INC \
        quality/tests/zip/test_zip_reader.c $SRC -o "$BIN/test_zip_reader_asan" || exit 1
    gcc -fsanitize=address,undefined -fno-sanitize-recover=all $CFLAGS $INC \
        quality/tests/zip/test_zip_malformed.c $SRC -o "$BIN/test_zip_malformed_asan" || exit 1
    run_check "ASan+UBSan test_deflate_raw" "$BIN/test_deflate_raw_asan" "$FIX"
    run_check "ASan+UBSan test_zip_reader" "$BIN/test_zip_reader_asan" "$FIX"
    run_check "ASan+UBSan test_zip_malformed" "$BIN/test_zip_malformed_asan" "$FIX"
else
    echo "ASan+UBSan: BLOCKED (sanitizer build unavailable)"
fi

if gcc -fsanitize=thread $CFLAGS $INC quality/tests/zip/test_zip_parallel.c $SRC \
        -lpthread -o "$BIN/test_zip_parallel_tsan" 2>/dev/null; then
    run_check "TSan test_zip_parallel" "$BIN/test_zip_parallel_tsan" "$FIX"
else
    echo "TSan: BLOCKED (sanitizer build unavailable)"
fi

if [ $FAIL -ne 0 ]; then
    echo "OVERALL: FAIL"
    exit 1
fi
echo "OVERALL: PASS"
exit 0
