cmake_minimum_required(VERSION 3.20)

if (BHARAT_AUTOMOTIVE_PROFILE)
    bharat_configure_userspace_binary(
        TARGET sensor_hub_service
        SOURCES
            main.c
            hub_core.c
            registry.c
            plausibility.c
            freshness.c
        LIBS
            bharat_libruntime
            bharat_libipc
            bharat_libcap
    )
    target_include_directories(sensor_hub_service PRIVATE ${CMAKE_SOURCE_DIR}/core/services/include ${CMAKE_SOURCE_DIR}/core/drivers/include)
endif()

# The program of the static runtime
if(BHARAT_BUILD_SVC_SENSOR_HUB)
    add_executable(sensor_hub
        sensor_program.c
        hub_core.c
        ${CMAKE_SOURCE_DIR}/core/lib/runtime/src/freestanding_string.c
    )
    target_link_libraries(sensor_hub PRIVATE bharat_user_buildopts bharat_freestanding bharat_syscall
        bharatlibc_headers)
    target_include_directories(sensor_hub PRIVATE
        ${CMAKE_SOURCE_DIR}/core/lib/include
        ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
        ${CMAKE_SOURCE_DIR}/core/lib/vm/include
    )
    bharat_configure_userspace_binary(sensor_hub NO_CRT0)
    target_link_options(sensor_hub PRIVATE -static)
endif()
