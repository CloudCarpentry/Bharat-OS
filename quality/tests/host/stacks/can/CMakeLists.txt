cmake_minimum_required(VERSION 3.20)
project(bharatos_isotp_host_test C)

add_executable(test_isotp
    test_isotp.c
    ../../../../../core/stacks/can/isotp/isotp.c
)
target_include_directories(test_isotp PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../../../core/stacks/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../../../interface/include
)
target_compile_options(test_isotp PRIVATE
    -std=c11 -ffreestanding -fno-builtin
    -Wall -Wextra -Werror
)
enable_testing()
add_test(NAME host_test_isotp COMMAND test_isotp)

add_executable(test_uds
    test_uds.c
    ../../../../../core/stacks/can/uds/uds.c
)
target_include_directories(test_uds PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../../../core/stacks/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../../../interface/include
)
target_compile_options(test_uds PRIVATE
    -std=c11 -ffreestanding -fno-builtin
    -Wall -Wextra -Werror
)
add_test(NAME host_test_uds COMMAND test_uds)

add_executable(uds_demo
    ../../../../../core/stacks/can/isotp/isotp_demo.c
    ../../../../../core/stacks/can/isotp/isotp.c
    ../../../../../core/stacks/can/uds/uds.c
)
target_include_directories(uds_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../../../core/stacks/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../../../interface/include
)
