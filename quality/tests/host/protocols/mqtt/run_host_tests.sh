#!/usr/bin/env bash
# Isolated host-test runner for BH-IND-003A/003B/003C MQTT 3.1.1 codec, stream
# parser and client state machine with subscriptions and incoming dispatch.
# Keeps the shared quality/tests/host/CMakeLists.txt untouched.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "${SCRIPT_DIR}/../../../../.." && pwd)"
BUILD_DIR="${BUILD_DIR:-/tmp/bharat_mqtt_host_tests}"
SANITIZE=0
for arg in "$@"; do
    case "$arg" in
        --sanitize) SANITIZE=1 ;;
        *) echo "usage: $0 [--sanitize]" >&2; exit 2 ;;
    esac
done

mkdir -p "${BUILD_DIR}"
CC="${CC:-cc}"
CFLAGS=(-std=c11 -O2 -Wall -Wextra -Werror -UNDEBUG)
if [[ "${SANITIZE}" -eq 1 ]]; then
    CFLAGS+=(-g -fsanitize=address,undefined -fno-omit-frame-pointer)
fi
INC=(-I"${ROOT}/core/stacks/include")
LIB=(
    "${ROOT}/core/stacks/mqtt/mqtt_codec.c"
    "${ROOT}/core/stacks/mqtt/mqtt_stream.c"
    "${ROOT}/core/stacks/mqtt/mqtt_client.c"
)

echo "[1/3] Building and running MQTT codec tests"
"${CC}" "${CFLAGS[@]}" "${INC[@]}" \
    "${SCRIPT_DIR}/test_mqtt_codec.c" "${LIB[@]}" \
    -o "${BUILD_DIR}/test_mqtt_codec"
"${BUILD_DIR}/test_mqtt_codec"

echo "[2/3] Building and running MQTT stream parser tests"
"${CC}" "${CFLAGS[@]}" "${INC[@]}" \
    "${SCRIPT_DIR}/test_mqtt_stream.c" "${LIB[@]}" \
    -o "${BUILD_DIR}/test_mqtt_stream"
"${BUILD_DIR}/test_mqtt_stream"

echo "[3/3] Building and running MQTT client state machine tests"
"${CC}" "${CFLAGS[@]}" "${INC[@]}" \
    "${SCRIPT_DIR}/test_mqtt_client.c" "${LIB[@]}" \
    -o "${BUILD_DIR}/test_mqtt_client"
"${BUILD_DIR}/test_mqtt_client"

echo "PASS: all MQTT host tests (sanitize=${SANITIZE})"
