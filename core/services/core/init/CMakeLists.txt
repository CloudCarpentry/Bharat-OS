cmake_minimum_required(VERSION 3.20)
project(BharatOS_Services_Init C ASM)

option(BHARAT_INIT_ENABLE_HANDOFF "Enable handoff to servicemgr" ON)
option(BHARAT_INIT_ENABLE_RETRY "Enable service start retries" ON)
option(BHARAT_INIT_ENABLE_STATUS_QUERY "Enable boot status querying/logging" ON)
option(BHARAT_INIT_ENABLE_OPTIONAL_SERVICES "Enable optional services (ignored if tiny)" ON)

# Add the executable target for the init service
add_executable(init
    init_main.c
    init_manifest.c
    init_profile.c
    init_runtime.c
    init_status.c
    init_handoff.c
    init_rollback.c
    init_boot_context_utils.c
    init_graph.c
    init_events.c
    init_vm_check.c
)
target_link_libraries(init PRIVATE bharat_user_buildopts bharat_freestanding bharat_syscall)
if(BHARAT_SMP_BENCHMARK)
    target_compile_definitions(init PRIVATE BHARAT_SMP_BENCHMARK=1)
    target_sources(init PRIVATE ${CMAKE_SOURCE_DIR}/quality/benchmarks/user/program_bench.c)
    target_include_directories(init PRIVATE ${CMAKE_SOURCE_DIR}/quality/benchmarks/user)
endif()
if(BHARAT_RESPONSE_BENCHMARK)
    target_include_directories(init PRIVATE ${CMAKE_SOURCE_DIR}/quality/benchmarks/user)
    target_compile_definitions(init PRIVATE $<$<BOOL:${BHARAT_IPC_CALLER_PAYS}>:BH_RESPONSE_CALLER_PAYS>)
endif()
if(BHARAT_INIT_CORE_BOOTSTRAP_ONLY)
    target_compile_definitions(init PRIVATE BHARAT_INIT_CORE_BOOTSTRAP_ONLY)
endif()
if(BHARAT_BUILD_SVC_LINUX_HELLO)
    target_compile_definitions(init PRIVATE BHARAT_INIT_CHECK_LINUX_PROGRAM)
endif()
if(BHARAT_BUILD_SVC_MACHINE_SUPERVISOR)
    target_sources(init PRIVATE init_machine.c)
    target_compile_definitions(init PRIVATE BHARAT_INIT_START_MACHINE)
endif()
if(BHARAT_LINUX_BENCHMARK)
    target_compile_definitions(init PRIVATE BHARAT_LINUX_BENCHMARK=1)
endif()
# Set by tools/build/service_graph.py, which also decides that the program is packed
if(BHARAT_BUILD_SVC_GUI_SHOWCASE)
    target_compile_definitions(init PRIVATE BHARAT_INIT_START_DESKTOP)
endif()
if(BHARAT_BUILD_SVC_MOBILE_TELEPHONY OR BHARAT_BUILD_SVC_DEVICE_POWER OR "${BHARAT_DEVICE_PROFILE}" STREQUAL "MOBILE")
    target_compile_definitions(init PRIVATE BHARAT_INIT_START_MOBILE_SERVICES)
    target_include_directories(init PRIVATE
        ${CMAKE_SOURCE_DIR}/interface/contracts/mobile
        ${CMAKE_SOURCE_DIR}/interface/contracts/power
    )
endif()
if("${BHARAT_GUI_LEVEL}" STREQUAL "windows")
    target_compile_definitions(init PRIVATE BHARAT_INIT_START_WINDOW_PROGRAMS)
endif()

if(BHARAT_BUILD_SVC_NATIVE_AI_DEMO)
    target_compile_definitions(init PRIVATE BHARAT_INIT_START_NATIVE_AI_DEMO)
endif()

# Link against the foundational Phase 1 user-space libraries
target_link_libraries(init PUBLIC runtime ipc cap bharat_libnamesvc bharat_libvm)

# Configure compiler flags based on init options
if(BHARAT_INIT_ENABLE_HANDOFF)
    target_compile_definitions(init PRIVATE BHARAT_INIT_ENABLE_HANDOFF)
endif()
if(BHARAT_INIT_ENABLE_RETRY)
    target_compile_definitions(init PRIVATE BHARAT_INIT_ENABLE_RETRY)
endif()
if(BHARAT_INIT_ENABLE_STATUS_QUERY)
    target_compile_definitions(init PRIVATE BHARAT_INIT_ENABLE_STATUS_QUERY)
endif()

if(DEFINED BHARAT_DEFAULT_INIT_PROFILE AND NOT BHARAT_DEFAULT_INIT_PROFILE STREQUAL "")
    target_compile_definitions(init PRIVATE BHARAT_DEFAULT_INIT_PROFILE="${BHARAT_DEFAULT_INIT_PROFILE}")
    target_compile_definitions(init PRIVATE BHARAT_INIT_PROFILE_SELECT_${BHARAT_DEFAULT_INIT_PROFILE})
endif()

# Keep the build freestanding and warning-clean
bharat_configure_userspace_binary(init)
