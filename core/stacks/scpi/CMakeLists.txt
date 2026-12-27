cmake_minimum_required(VERSION 3.20)

add_library(bharatos_stack_scpi STATIC
    scpi_core.c
    scpi_virt_instr.c
)
target_include_directories(bharatos_stack_scpi PUBLIC
    ${CMAKE_SOURCE_DIR}/core/stacks/include
)
target_compile_options(bharatos_stack_scpi PRIVATE -ffreestanding -fno-builtin)
