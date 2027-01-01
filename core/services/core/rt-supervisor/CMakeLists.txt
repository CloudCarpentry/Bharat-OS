cmake_minimum_required(VERSION 3.20)
project(BharatOS_Services_RtSupervisor C ASM)

# Add the executable target for the rt-supervisor service
add_executable(rt-supervisor
    rt_supervisor.c
    rt_programs.c
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/src/freestanding_string.c
)
target_link_libraries(rt-supervisor PRIVATE bharat_user_buildopts bharat_freestanding bharat_syscall
    bharatlibc_headers)
target_include_directories(rt-supervisor PRIVATE
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/core/lib/vm/include
)
# Its checks run once at the start, so size counts more than speed: the programs of a small device
# have 128 KiB between the middle of its RAM and the device tree
target_compile_options(rt-supervisor PRIVATE -Os)
# Its checks of the time that the product keeps for the system and for locks need the numbers
foreach(kind SYSTEM LOCK)
    string(REPLACE ";" "," kept_us "${BHARAT_SCHED_${kind}_BUDGET_US}")
    target_compile_definitions(rt-supervisor PRIVATE "BH_${kind}_BUDGETS_US=${kept_us}"
        BH_RT_KEEPS_${kind}_TIME=$<BOOL:${BHARAT_SCHED_KEEPS_${kind}_TIME}>)
endforeach()
target_compile_definitions(rt-supervisor PRIVATE BH_KEPT_PERIOD_US=${BHARAT_SCHED_SYSTEM_PERIOD_US})
# An industry pack can leave out the program that checks the C library
if(DEFINED BHARAT_BUILD_SVC_RT_LIBC AND NOT BHARAT_BUILD_SVC_RT_LIBC)
    target_compile_definitions(rt-supervisor PRIVATE BH_RT_IMAGE_HAS_LIBC_CHECK=0)
else()
    target_compile_definitions(rt-supervisor PRIVATE BH_RT_IMAGE_HAS_LIBC_CHECK=1)
endif()
target_compile_definitions(rt-supervisor PRIVATE
    BH_RT_HAS_RESERVED_OBJECTS=$<STREQUAL:${BHARAT_KMEM_ALLOCATOR},RT_POOL_STRICT>
    BH_RT_HAS_WATCHDOG=$<BOOL:${BHARAT_ENABLE_WATCHDOG}>
    BH_RT_HAS_CONVEYOR=$<BOOL:${BHARAT_BUILD_SVC_CONVEYOR_SIMULATOR}>
    BH_RT_HAS_ENERGY=$<BOOL:${BHARAT_BUILD_SVC_ENERGY_LOGGER_APP}>
    BH_RT_HAS_SUPERVISION=$<BOOL:${BHARAT_ENABLE_SERVICE_SUPERVISION}>)
if(BHARAT_ENABLE_WATCHDOG)
    target_sources(rt-supervisor PRIVATE rt_watchdog.c)
endif()
if(BHARAT_ENABLE_SERVICE_SUPERVISION)
    target_sources(rt-supervisor PRIVATE rt_services.c
        ${CMAKE_SOURCE_DIR}/core/lib/supervision/heartbeat.c
        ${CMAKE_SOURCE_DIR}/core/lib/supervision/service_supervision.c)
endif()
if(BHARAT_BUILD_SVC_CONVEYOR_SIMULATOR)
    if(NOT BHARAT_ENABLE_SERVICE_SUPERVISION)
        message(FATAL_ERROR "The conveyor needs BHARAT_ENABLE_SERVICE_SUPERVISION")
    endif()
    target_sources(rt-supervisor PRIVATE rt_conveyor.c)
endif()
if(BHARAT_BUILD_SVC_ENERGY_LOGGER_APP)
    if(NOT BHARAT_BUILD_SVC_ENERGY_METER_SIMULATOR)
        message(FATAL_ERROR "The energy logger needs the energy meter simulator")
    endif()
    target_sources(rt-supervisor PRIVATE rt_energy.c)
endif()
if(BHARAT_RESPONSE_BENCHMARK)
    target_include_directories(rt-supervisor PRIVATE ${CMAKE_SOURCE_DIR}/quality/benchmarks/user)
    target_compile_definitions(rt-supervisor PRIVATE $<$<BOOL:${BHARAT_IPC_CALLER_PAYS}>:BH_RESPONSE_CALLER_PAYS>)
endif()
target_compile_definitions(rt-supervisor PRIVATE BH_CONVEYOR_ASKS=$<BOOL:${BHARAT_IPC_URGENT_REQUESTS}>)
bharat_configure_userspace_binary(rt-supervisor NO_CRT0)
target_link_options(rt-supervisor PRIVATE -static)
