cmake_minimum_required(VERSION 3.20)

add_library(bharatos_stack_modbus STATIC
    modbus_crc.c
    modbus_frame.c
    modbus_stream.c
    modbus_rtu_stream.c
    modbus_server.c
    modbus_client.c
    energy_monitor.c
    device_health.c
)
target_include_directories(bharatos_stack_modbus PUBLIC
    ${CMAKE_SOURCE_DIR}/core/stacks/include
)
target_compile_options(bharatos_stack_modbus PRIVATE -ffreestanding -fno-builtin)
