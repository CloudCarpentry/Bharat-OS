cmake_minimum_required(VERSION 3.20)

add_library(bharatos_stack_can STATIC
    core/can_route.c
    core/can_filter.c
    isotp/isotp.c
    uds/uds.c
)
target_include_directories(bharatos_stack_can PUBLIC
    ${CMAKE_SOURCE_DIR}/core/stacks/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/services/include
    ${CMAKE_SOURCE_DIR}/core/drivers/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
)
target_compile_options(bharatos_stack_can PRIVATE -ffreestanding -fno-builtin)
