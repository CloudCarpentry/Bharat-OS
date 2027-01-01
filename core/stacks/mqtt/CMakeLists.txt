cmake_minimum_required(VERSION 3.20)

add_library(bharatos_stack_mqtt STATIC
    mqtt_codec.c
    mqtt_stream.c
    mqtt_client.c
)
target_include_directories(bharatos_stack_mqtt PUBLIC
    ${CMAKE_SOURCE_DIR}/core/stacks/include
)
target_compile_options(bharatos_stack_mqtt PRIVATE -ffreestanding -fno-builtin)
