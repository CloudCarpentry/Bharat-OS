add_library(k_sched OBJECT
    sched.c
    sched_queue.c
    sched_deadline.c
    sched_policy.c
    sched_diag.c
    sched_core.c
    sched_smp_check.c
    sched_completion_protocol.c
    sched_runqueue.c
    sched_thread.c
    sched_wait.c
    wait_source.c
    sched_rt.c
    sched_gp.c
    sched_migrate.c
    sched_cpu_watch.c
    sched_idle.c
    sched_budget.c
    sched_pi.c
    sched_router.c
    sched_deg.c
    algo_matrix.c
    sched_invariants.c
    cpu_partition.c
    cpu_partition_validate.c
    execution_mode.c
)

target_sources(k_sched PRIVATE sched_test_support.c)
if(BHARAT_SMP_FAULT_TEST)
    target_sources(k_sched PRIVATE sched_fault_check.c)
endif()
if(BHARAT_SMP_BENCHMARK)
    target_sources(k_sched PRIVATE
        ${CMAKE_SOURCE_DIR}/quality/benchmarks/kernel/smp_bench.c
        ${CMAKE_SOURCE_DIR}/quality/benchmarks/kernel/smp_load.c
        ${CMAKE_SOURCE_DIR}/quality/benchmarks/kernel/kmem_bench.c
        ${CMAKE_SOURCE_DIR}/quality/benchmarks/kernel/rt_bench.c)
    target_include_directories(k_sched PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
endif()
if(BHARAT_RESPONSE_BENCHMARK)
    target_sources(k_sched PRIVATE ${CMAKE_SOURCE_DIR}/quality/benchmarks/kernel/hold_times.c)
    target_include_directories(k_sched PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
endif()

target_include_directories(k_sched PRIVATE ../../include ${BHARAT_GENERATED_INCLUDE_DIR} ${CMAKE_SOURCE_DIR}/core/personalities/runtime/include ${CMAKE_SOURCE_DIR}/interface/include ${CMAKE_SOURCE_DIR}/core/lib/include ${BHARAT_BOOT_INCLUDE_DIR})
target_link_libraries(k_sched PRIVATE bharat_freestanding bharat_kernel_buildopts)

add_test(
    NAME sched.k_sched.build
    COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target k_sched
)
add_test(
    NAME sched.k_test_support.build
    COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target k_test_support
)
