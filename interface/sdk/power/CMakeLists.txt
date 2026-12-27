set(POWER_SDK_SRCS
    bharat_power_sdk.c
    battery_client.c
)
if(COMMAND bharat_configure_userspace_binary)
    list(APPEND POWER_SDK_SRCS bharat_power_native_ipc.c)
endif()

add_library(bharat_sdk_power STATIC ${POWER_SDK_SRCS})
target_include_directories(bharat_sdk_power PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/interface/contracts/power
)
if(COMMAND bharat_configure_userspace_binary)
    target_include_directories(bharat_sdk_power PUBLIC
        ${CMAKE_SOURCE_DIR}/interface/include
        ${CMAKE_SOURCE_DIR}/core/lib/include
        ${CMAKE_SOURCE_DIR}/core/lib/ipc/include
        ${CMAKE_SOURCE_DIR}/core/lib/namesvc/include
    )
    target_link_libraries(bharat_sdk_power PRIVATE
        bharat_user_buildopts
        bharat_libcmin
        bharatc
        bharat_freestanding
        bharat_libipc
        bharat_libnamesvc
    )
    if(COMMAND bharat_configure_userspace_library)
        bharat_configure_userspace_library(bharat_sdk_power)
    endif()
endif()
