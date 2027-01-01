cmake_minimum_required(VERSION 3.20)

find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(EV_DBC_FILE "${CMAKE_CURRENT_SOURCE_DIR}/vehicle_ev.dbc")
set(EV_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(EV_GEN_HDR "${EV_GEN_DIR}/vehicle_signal_catalogue.h")
set(EV_GEN_SRC "${EV_GEN_DIR}/vehicle_signal_catalogue.c")

add_custom_command(
    OUTPUT "${EV_GEN_HDR}" "${EV_GEN_SRC}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${EV_GEN_DIR}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/vehicle/dbc_codegen.py"
            --input "${EV_DBC_FILE}"
            --output-dir "${EV_GEN_DIR}"
            --controller-id 0
            --freshness-us 100000
            --metadata
    DEPENDS "${EV_DBC_FILE}" "${CMAKE_SOURCE_DIR}/tools/vehicle/dbc_codegen.py"
    COMMENT "Generating EV multi-ECU CAN signal catalogue from vehicle_ev.dbc"
    VERBATIM
)

add_library(bharat_automotive_multi_ecu_demo STATIC
    src/ecu_battery.c
    src/ecu_motor.c
    src/ecu_thermal.c
    src/ecu_diag.c
    src/central_monitor.c
    "${EV_GEN_SRC}"
    "${EV_GEN_HDR}"
)

target_include_directories(bharat_automotive_multi_ecu_demo PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${EV_GEN_DIR}"
    "${CMAKE_SOURCE_DIR}/core/lib/can_client/include"
    "${CMAKE_SOURCE_DIR}/core/stacks/include"
    "${CMAKE_SOURCE_DIR}/core/stacks/vehicle/include"
    "${CMAKE_SOURCE_DIR}/core/services/include"
    "${CMAKE_SOURCE_DIR}/core/drivers/include"
    "${CMAKE_SOURCE_DIR}/interface/include"
)

target_link_libraries(bharat_automotive_multi_ecu_demo PUBLIC
    bharat_libcan_client
    bharatos_stack_can
    bharatos_stack_vehicle
    bharat_freestanding
)

if(CMAKE_CROSSCOMPILING AND COMMAND bharat_configure_userspace_library)
    bharat_configure_userspace_library(bharat_automotive_multi_ecu_demo)
endif()
