add_executable(test_power_wp004 test_power_wp004.c)
target_link_libraries(test_power_wp004 PRIVATE
    bharat_sdk_power
    bharat_service_device_power
    bharat_drivers_power
)
add_test(NAME power_wp004_host COMMAND test_power_wp004)
