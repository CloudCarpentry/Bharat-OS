cmake_minimum_required(VERSION 3.20)
project(BharatOS_Services_RtLibc C ASM)

# Ordinary program with main() that uses the C library. rt-supervisor starts it.
add_executable(rt_libc main.c $<TARGET_OBJECTS:bharat_sdk_threads_example>)
target_link_libraries(rt_libc PRIVATE bharat_user_buildopts bharat_freestanding bharat_syscall
    bharat_sdk_threads bharat_libruntime bharat_libvm bharatc)
bharat_configure_userspace_binary(rt_libc)
target_link_options(rt_libc PRIVATE -static)
