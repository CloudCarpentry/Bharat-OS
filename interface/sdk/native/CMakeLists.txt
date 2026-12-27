# The part of the SDK that programs in this tree use on Bharat-OS. The SDK itself is a project
# of its own (interface/sdk/CMakeLists.txt).

add_library(bharat_sdk_threads STATIC ../lib/process/thread.c ../lib/process/thread_native.c)
target_include_directories(bharat_sdk_threads
    PUBLIC ${CMAKE_SOURCE_DIR}/interface/sdk/include
    PRIVATE ../lib/internal ${CMAKE_SOURCE_DIR}/core/lib/include ${CMAKE_SOURCE_DIR}/core/lib/vm/include)
target_link_libraries(bharat_sdk_threads PRIVATE bharat_user_buildopts bharat_libruntime bharat_syscall)
bharat_configure_userspace_library(bharat_sdk_threads)

# The example, as a function that the programs of the boot check call. It gets no headers but
# the public ones, so it does not build if it needs others.
add_library(bharat_sdk_threads_example OBJECT ../examples/threads/main.c)
target_link_libraries(bharat_sdk_threads_example PRIVATE bharat_user_buildopts)
target_compile_definitions(bharat_sdk_threads_example PRIVATE main=bh_sdk_threads_example)
set_target_properties(bharat_sdk_threads_example PROPERTIES
    INCLUDE_DIRECTORIES ${CMAKE_SOURCE_DIR}/interface/sdk/include)
bharat_configure_userspace_library(bharat_sdk_threads_example)
