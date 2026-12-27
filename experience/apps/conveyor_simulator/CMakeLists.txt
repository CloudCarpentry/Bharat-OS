cmake_minimum_required(VERSION 3.20)

# Plays the machine for tests: no part of a product
add_executable(conveyor_simulator
    main.c
    conveyor_model.c
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/src/freestanding_string.c
)
target_link_libraries(conveyor_simulator PRIVATE bharat_user_buildopts bharat_freestanding bharat_syscall
    bharatlibc_headers)
target_include_directories(conveyor_simulator PRIVATE
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/core/lib/vm/include
)
bharat_configure_userspace_binary(conveyor_simulator NO_CRT0)
target_link_options(conveyor_simulator PRIVATE -static)
