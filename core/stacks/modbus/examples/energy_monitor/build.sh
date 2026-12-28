#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "${SCRIPT_DIR}/../../../../.." && pwd)"
BUILD_DIR="${1:-${SCRIPT_DIR}/build}"
CC="${CC:-cc}"

mkdir -p "${BUILD_DIR}"

CFLAGS=(-std=c11 -O2 -Wall -Wextra -Werror -D_POSIX_C_SOURCE=200809L -D_XOPEN_SOURCE=600)
if [[ -n "${EXTRA_CFLAGS:-}" ]]; then
    read -r -a EXTRA <<< "${EXTRA_CFLAGS}"
    CFLAGS+=("${EXTRA[@]}")
fi
INCLUDES=(-I"${ROOT}/core/stacks/include" -I"${ROOT}/core/stacks/modbus/host")
LIB_SRCS=(
    "${ROOT}/core/stacks/modbus/modbus_crc.c"
    "${ROOT}/core/stacks/modbus/modbus_frame.c"
    "${ROOT}/core/stacks/modbus/modbus_stream.c"
    "${ROOT}/core/stacks/modbus/modbus_rtu_stream.c"
    "${ROOT}/core/stacks/modbus/modbus_server.c"
    "${ROOT}/core/stacks/modbus/modbus_client.c"
    "${ROOT}/core/stacks/modbus/energy_monitor.c"
)
HOST_SRCS=(
    "${ROOT}/core/stacks/modbus/host/modbus_tcp_posix.c"
    "${ROOT}/core/stacks/modbus/host/modbus_meter_server_posix.c"
    "${ROOT}/core/stacks/modbus/host/modbus_serial_posix.c"
    "${ROOT}/core/stacks/modbus/host/modbus_meter_serial_server_posix.c"
)

"${CC}" "${CFLAGS[@]}" "${INCLUDES[@]}" \
    "${SCRIPT_DIR}/modbus_energy_monitor.c" "${LIB_SRCS[@]}" "${HOST_SRCS[@]}" \
    -pthread -o "${BUILD_DIR}/modbus_energy_monitor"

"${CC}" "${CFLAGS[@]}" "${INCLUDES[@]}" \
    "${SCRIPT_DIR}/modbus_energy_demo.c" "${LIB_SRCS[@]}" "${HOST_SRCS[@]}" \
    -pthread -o "${BUILD_DIR}/modbus_energy_demo"

"${CC}" "${CFLAGS[@]}" "${INCLUDES[@]}" \
    "${SCRIPT_DIR}/modbus_serial_demo.c" "${LIB_SRCS[@]}" "${HOST_SRCS[@]}" \
    -pthread -o "${BUILD_DIR}/modbus_serial_demo"

"${CC}" "${CFLAGS[@]}" "${INCLUDES[@]}" \
    "${SCRIPT_DIR}/bench_modbus.c" "${LIB_SRCS[@]}" "${HOST_SRCS[@]}" \
    -pthread -o "${BUILD_DIR}/bench_modbus"

echo "Built ${BUILD_DIR}/modbus_energy_monitor, modbus_energy_demo, modbus_serial_demo and bench_modbus"
