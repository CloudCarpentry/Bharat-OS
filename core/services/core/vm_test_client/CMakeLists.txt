cmake_minimum_required(VERSION 3.20)
project(BharatOS_Services_VmTestClient C ASM)

# Program that init ends while its address space is lent to vm_manager
add_executable(vm_test_client main.c $<TARGET_OBJECTS:bharat_sdk_threads_example>)
if(BHARAT_SMP_BENCHMARK)
    target_sources(vm_test_client PRIVATE
        ${CMAKE_SOURCE_DIR}/quality/benchmarks/user/smp_bench_user.c
        ${CMAKE_SOURCE_DIR}/quality/benchmarks/user/parallel_bench.c)
    target_compile_definitions(vm_test_client PRIVATE BHARAT_SMP_BENCHMARK=1)
endif()
if(BHARAT_RESPONSE_BENCHMARK)
    target_include_directories(vm_test_client PRIVATE ${CMAKE_SOURCE_DIR}/quality/benchmarks/user)
endif()
if(BHARAT_BUILD_SVC_MACHINE_SUPERVISOR)
    target_compile_definitions(vm_test_client PRIVATE BH_VM_TEST_CLIENT_ASKS=1)
endif()
target_link_libraries(vm_test_client PRIVATE bharat_user_buildopts bharat_freestanding bharat_syscall
    bharat_sdk_threads runtime ipc cap bharat_libnamesvc bharat_libvm bharatc)
bharat_configure_userspace_binary(vm_test_client)
