add_library(bharat_sdk_power STATIC
    bharat_power_sdk.c
    battery_client.c
)
target_include_directories(bharat_sdk_power PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/interface/contracts/power
)
