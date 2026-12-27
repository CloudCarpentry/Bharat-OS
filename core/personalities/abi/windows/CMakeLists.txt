cmake_minimum_required(VERSION 3.20)

add_library(bharatos_personality_abi_windows STATIC
    src/nt_status.c
)

target_include_directories(bharatos_personality_abi_windows
    PUBLIC
        include
        ${CMAKE_SOURCE_DIR}/core/kernel/include
        ${CMAKE_SOURCE_DIR}/interface/include
)

target_link_libraries(bharatos_personality_abi_windows PRIVATE bharat_kernel_buildopts PUBLIC bharat_generated_includes)
