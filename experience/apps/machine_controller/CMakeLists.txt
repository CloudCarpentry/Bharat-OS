cmake_minimum_required(VERSION 3.20)

add_executable(machine_controller
    main.c
    belt_control.c
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/src/freestanding_string.c
)
target_link_libraries(machine_controller PRIVATE bharat_user_buildopts bharat_freestanding bharat_syscall
    bharatlibc_headers)
target_include_directories(machine_controller PRIVATE
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/core/lib/vm/include
)
bharat_configure_userspace_binary(machine_controller NO_CRT0)
target_link_options(machine_controller PRIVATE -static)
