option(BHARAT_POWER_MANAGEMENT "Enable native device power management framework" ON)
option(BHARAT_POWER_BACKEND_SIMULATED "Enable deterministic simulated power backend" ON)
option(BHARAT_POWER_PHYSICAL_PMIC "Enable physical PMIC drivers (unsupported stubs until board bring-up)" OFF)

if(BHARAT_POWER_MANAGEMENT)
    set(POWER_DRIVER_SRCS
        power_framework.c
        pmic/pmic_unsupported.c
    )
    if(BHARAT_POWER_BACKEND_SIMULATED)
        list(APPEND POWER_DRIVER_SRCS simulation/sim_power_backend.c)
    endif()
    add_library(bharat_drivers_power STATIC ${POWER_DRIVER_SRCS})
    target_include_directories(bharat_drivers_power PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/interface/contracts/power
    )
    if(COMMAND bharat_configure_userspace_library)
        target_link_libraries(bharat_drivers_power PRIVATE
            bharat_user_buildopts
            bharat_libcmin
            bharatc
            bharat_freestanding
        )
        bharat_configure_userspace_library(bharat_drivers_power)
    endif()
    if(BHARAT_POWER_BACKEND_SIMULATED)
        target_compile_definitions(bharat_drivers_power PUBLIC BHARAT_CONFIG_POWER_SIMULATED=1)
    endif()
endif()
