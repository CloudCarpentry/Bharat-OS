cmake_minimum_required(VERSION 3.20)
project(BharatOS_Services_RtTask C ASM)

# Real-time program that rt-supervisor starts, several at a time
add_executable(rt_task
    rt_task.c
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/src/freestanding_string.c
)
target_link_libraries(rt_task PRIVATE bharat_user_buildopts bharat_freestanding bharat_syscall)
target_include_directories(rt_task PRIVATE
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/core/lib/vm/include
)
# As for rt-supervisor: it only runs checks, and has to fit into the image of a small device
target_compile_options(rt_task PRIVATE -Os)
target_compile_definitions(rt_task PRIVATE
    BH_RT_HAS_RESERVED_OBJECTS=$<STREQUAL:${BHARAT_KMEM_ALLOCATOR},RT_POOL_STRICT>)
if(BHARAT_SCHED_KEEPS_LOCK_TIME)
    target_compile_definitions(rt_task PRIVATE BH_RT_HAS_LOCK_TIME=1)
endif()
if(BHARAT_IPC_URGENT_REQUESTS AND BHARAT_BUILD_SVC_CONVEYOR_SIMULATOR)
    target_compile_definitions(rt_task PRIVATE BH_RT_HAS_ASKERS=1)
endif()
if(BHARAT_RESPONSE_BENCHMARK)
    target_include_directories(rt_task PRIVATE ${CMAKE_SOURCE_DIR}/quality/benchmarks/user)
endif()
bharat_configure_userspace_binary(rt_task NO_CRT0)
target_link_options(rt_task PRIVATE -static)
