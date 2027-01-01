#!/usr/bin/env bash
# Isolated host-test runner for BH-PROTO-001 / 001B / 001C / 001D.
# Keeps the shared quality/tests/host/CMakeLists.txt untouched.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "${SCRIPT_DIR}/../../../../.." && pwd)"
BUILD_DIR="${BUILD_DIR:-/tmp/bharat_modbus_host_tests}"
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
INC=(-I"${ROOT}/core/stacks/include" -I"${ROOT}/core/stacks/modbus/host")
LIB=(
    "${ROOT}/core/stacks/modbus/modbus_crc.c"
    "${ROOT}/core/stacks/modbus/modbus_frame.c"
    "${ROOT}/core/stacks/modbus/modbus_stream.c"
    "${ROOT}/core/stacks/modbus/modbus_rtu_stream.c"
    "${ROOT}/core/stacks/modbus/modbus_server.c"
    "${ROOT}/core/stacks/modbus/modbus_client.c"
)
ENERGY_LIB=("${LIB[@]}" "${ROOT}/core/stacks/modbus/energy_monitor.c" "${ROOT}/core/stacks/modbus/device_health.c")
HOST=(
    "${ROOT}/core/stacks/modbus/host/modbus_tcp_posix.c"
    "${ROOT}/core/stacks/modbus/host/modbus_meter_server_posix.c"
)
SERIAL_HOST=(
    "${ROOT}/core/stacks/modbus/host/modbus_serial_posix.c"
    "${ROOT}/core/stacks/modbus/host/modbus_meter_serial_server_posix.c"
)

echo "[1/5] Building and running existing Modbus host test"
"${CC}" "${CFLAGS[@]}" "${INC[@]}" \
    "${SCRIPT_DIR}/test_modbus.c" "${LIB[@]}" \
    -o "${BUILD_DIR}/test_modbus"
"${BUILD_DIR}/test_modbus"

echo "[2/5] Building and running energy monitor tests"
"${CC}" "${CFLAGS[@]}" "${INC[@]}" \
    "${SCRIPT_DIR}/test_energy_monitor.c" "${ENERGY_LIB[@]}" \
    -o "${BUILD_DIR}/test_energy_monitor"
"${BUILD_DIR}/test_energy_monitor"

echo "[3/5] Building and running real POSIX TCP transport tests"
"${CC}" "${CFLAGS[@]}" -D_POSIX_C_SOURCE=200809L "${INC[@]}" \
    "${SCRIPT_DIR}/test_modbus_transport.c" "${ENERGY_LIB[@]}" "${HOST[@]}" \
    -pthread -o "${BUILD_DIR}/test_modbus_transport"
timeout 60 "${BUILD_DIR}/test_modbus_transport"

echo "[4/5] Building and running deterministic RTU stream tests"
"${CC}" "${CFLAGS[@]}" "${INC[@]}" \
    "${SCRIPT_DIR}/test_modbus_rtu.c" "${ENERGY_LIB[@]}" \
    -o "${BUILD_DIR}/test_modbus_rtu"
"${BUILD_DIR}/test_modbus_rtu"

echo "[5/5] Building and running PTY serial transport tests"
"${CC}" "${CFLAGS[@]}" -D_POSIX_C_SOURCE=200809L -D_XOPEN_SOURCE=600 "${INC[@]}" \
    "${SCRIPT_DIR}/test_modbus_serial.c" "${ENERGY_LIB[@]}" "${SERIAL_HOST[@]}" \
    -pthread -o "${BUILD_DIR}/test_modbus_serial"
timeout 60 "${BUILD_DIR}/test_modbus_serial"

echo "PASS: all Modbus host tests (sanitize=${SANITIZE})"
