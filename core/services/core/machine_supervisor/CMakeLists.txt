cmake_minimum_required(VERSION 3.20)
project(BharatOS_Services_MachineSupervisor C ASM)

if(NOT BHARAT_SCHED_BUDGET_REQUIRED OR NOT BHARAT_ENABLE_SERVICE_SUPERVISION)
    message(FATAL_ERROR "machine_supervisor needs BHARAT_SCHED_BUDGET_REQUIRED and BHARAT_ENABLE_SERVICE_SUPERVISION")
endif()
set(_supervisor ${CMAKE_SOURCE_DIR}/core/services/core/rt-supervisor)
add_executable(machine_supervisor
    main.c
    ${_supervisor}/rt_programs.c
    ${_supervisor}/rt_conveyor.c
    ${CMAKE_SOURCE_DIR}/core/lib/supervision/heartbeat.c
    ${CMAKE_SOURCE_DIR}/core/lib/supervision/service_supervision.c
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/src/freestanding_string.c
)
target_link_libraries(machine_supervisor PRIVATE bharat_user_buildopts bharat_freestanding bharat_syscall
    bharatlibc_headers)
target_include_directories(machine_supervisor PRIVATE
    ${_supervisor}
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/core/lib/vm/include
)
# The load of its check takes its time out of the budget that the supervisor has itself
target_compile_definitions(machine_supervisor PRIVATE BH_CONVEYOR_LOAD_US=3000U)
target_compile_definitions(machine_supervisor PRIVATE BH_CONVEYOR_ASKS=$<BOOL:${BHARAT_IPC_URGENT_REQUESTS}>)
bharat_configure_userspace_binary(machine_supervisor NO_CRT0)
target_link_options(machine_supervisor PRIVATE -static)
