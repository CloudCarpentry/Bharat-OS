cmake_minimum_required(VERSION 3.20)

# init starts this program to check that Linux programs run. The Linux compiler of the build
# machine makes it, not the compiler and the flags of Bharat-OS.
find_program(BHARAT_LINUX_PROGRAM_CC NAMES x86_64-linux-gnu-gcc gcc
             DOC "C compiler for x86_64 Linux programs, with a static C library")
if(NOT BHARAT_LINUX_PROGRAM_CC)
    message(FATAL_ERROR "BHARAT_ENABLE_COMPAT_LINUX needs gcc for x86_64 Linux and its static C library (Ubuntu: gcc libc6-dev, elsewhere gcc-x86-64-linux-gnu)")
endif()

set(LINUX_HELLO ${CMAKE_CURRENT_BINARY_DIR}/linux_hello)
add_custom_command(
    OUTPUT ${LINUX_HELLO}
    COMMAND ${BHARAT_LINUX_PROGRAM_CC} -m64 -O2 -Wall -Wextra -Werror -static-pie -s
            ${CMAKE_CURRENT_SOURCE_DIR}/main.c ${CMAKE_CURRENT_SOURCE_DIR}/threads.c -pthread -o ${LINUX_HELLO}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/main.c ${CMAKE_CURRENT_SOURCE_DIR}/threads.c
            ${CMAKE_CURRENT_SOURCE_DIR}/threads.h
    COMMENT "Building the Linux program linux_hello"
    VERBATIM)
add_custom_target(linux_hello_program ALL DEPENDS ${LINUX_HELLO})
