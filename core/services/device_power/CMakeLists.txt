option(BHARAT_DEVICE_POWER_SERVICE "Enable reusable device power, battery, and thermal policy service" ON)

if(BHARAT_DEVICE_POWER_SERVICE)
    add_library(bharat_service_device_power STATIC
        battery_monitor.c
        charging_policy.c
        power_events.c
        power_state.c
        thermal_policy_svc.c
        power_backend_adapter.c
    )
    target_include_directories(bharat_service_device_power PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/interface/contracts/power
    )
endif()
