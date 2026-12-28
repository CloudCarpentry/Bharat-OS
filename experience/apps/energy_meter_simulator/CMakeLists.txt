cmake_minimum_required(VERSION 3.20)

# Simulated read-only meter. It exchanges encoded Modbus RTU frames over IPC.
add_executable(energy_meter_simulator
    main.c
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/src/freestanding_string.c
)
target_link_libraries(energy_meter_simulator PRIVATE bharat_user_buildopts bharat_freestanding
    bharat_syscall bharatlibc_headers bharatos_stack_modbus)
target_include_directories(energy_meter_simulator PRIVATE
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/core/lib/vm/include
    ${CMAKE_SOURCE_DIR}/core/stacks/include
)
bharat_configure_userspace_binary(energy_meter_simulator NO_CRT0)
target_link_options(energy_meter_simulator PRIVATE -static)
