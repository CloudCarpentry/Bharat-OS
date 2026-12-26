cmake_minimum_required(VERSION 3.20)
project(BharatOS_Services_RtSupervisor C ASM)

# Add the executable target for the rt-supervisor service
add_executable(rt-supervisor
    rt_supervisor.c
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/src/freestanding_string.c
)
target_link_libraries(rt-supervisor PRIVATE bharat_user_buildopts bharat_freestanding bharat_syscall
    bharatlibc_headers)
target_include_directories(rt-supervisor PRIVATE
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/core/lib/vm/include
)
bharat_configure_userspace_binary(rt-supervisor NO_CRT0)
target_link_options(rt-supervisor PRIVATE -static)
