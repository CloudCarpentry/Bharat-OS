cmake_minimum_required(VERSION 3.20)

# Native energy logger. It uses the portable Modbus and energy monitor code and
# the native IPC transport. It has no POSIX host transport dependency.
add_executable(energy_logger
    main.c
    ${CMAKE_SOURCE_DIR}/core/lib/energy/energy_native_transport.c
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/src/freestanding_string.c
)
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    target_sources(energy_logger PRIVATE
        ${CMAKE_SOURCE_DIR}/core/lib/runtime/src/divide.c
    )
endif()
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
target_compile_definitions(energy_logger PRIVATE
    BH_ENERGY_LOG_POLL_INTERVAL_NS=100000000ULL
    BH_ENERGY_LOG_RECOVERY_INTERVAL_NS=100000000ULL
    BH_ENERGY_LOG_TIMEOUT_NS=50000000ULL
)
