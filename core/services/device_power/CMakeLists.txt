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

    if(COMMAND bharat_configure_userspace_library)
        target_link_libraries(bharat_service_device_power PRIVATE
            bharat_user_buildopts
            bharat_libcmin
            bharatc
            bharat_freestanding
        )
        bharat_configure_userspace_library(bharat_service_device_power)
    endif()
    if(COMMAND bharat_configure_userspace_binary)
        add_executable(device_power
            main.c
        )
        target_include_directories(device_power PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}
            ${CMAKE_SOURCE_DIR}/interface/contracts/power
            ${CMAKE_SOURCE_DIR}/core/drivers/power
            ${CMAKE_SOURCE_DIR}/interface/include
            ${CMAKE_SOURCE_DIR}/core/lib/include
            ${CMAKE_SOURCE_DIR}/core/lib/ipc/include
            ${CMAKE_SOURCE_DIR}/core/lib/namesvc/include
        )
        target_link_libraries(device_power PRIVATE
            bharat_service_device_power
            bharat_drivers_power
            bharat_user_buildopts
            bharat_libcmin
            bharatc
            bharat_freestanding
            bharat_libruntime
            bharat_libipc
            bharat_libcap_base
            bharat_libnamesvc
        )
        bharat_configure_userspace_binary(device_power)
    endif()
endif()
