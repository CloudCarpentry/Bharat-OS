cmake_minimum_required(VERSION 3.20)

# Native energy logger. It uses the portable Modbus and energy monitor code and
# the native IPC transport. It has no POSIX host transport dependency.
add_executable(energy_logger
    main.c
    ${CMAKE_SOURCE_DIR}/core/lib/energy/energy_native_transport.c
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/src/freestanding_string.c
)
target_link_libraries(energy_logger PRIVATE bharat_user_buildopts bharat_freestanding
    bharat_syscall bharatlibc_headers bharatos_stack_modbus)
target_include_directories(energy_logger PRIVATE
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/core/lib/vm/include
    ${CMAKE_SOURCE_DIR}/core/stacks/include
)
bharat_configure_userspace_binary(energy_logger NO_CRT0)
target_link_options(energy_logger PRIVATE -static)
