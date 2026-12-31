cmake_minimum_required(VERSION 3.20)
project(BharatOS_Services_XipDemo C ASM)

add_executable(xip_demo
    xip_demo.c
)
target_link_libraries(xip_demo PRIVATE bharat_user_buildopts bharat_freestanding bharat_syscall)
target_include_directories(xip_demo PRIVATE
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/core/lib/vm/include
)
target_compile_options(xip_demo PRIVATE -msmall-data-limit=4096 -fno-pie -fno-pic)
target_link_options(xip_demo PRIVATE
    -nostdlib
    -fuse-ld=lld
    -static
    -Wl,--build-id=none
    -Wl,-z,max-page-size=4096
    -T ${CMAKE_CURRENT_SOURCE_DIR}/xip_demo.ld
)
set_target_properties(xip_demo PROPERTIES LINK_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/xip_demo.ld)
