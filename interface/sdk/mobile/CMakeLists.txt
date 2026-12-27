add_library(bharat_sdk_mobile STATIC
    bharat_mobile_sdk.c
    bharat_mobile_native_ipc.c
)
target_include_directories(bharat_sdk_mobile PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/interface/contracts/mobile
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/lib/ipc/include
    ${CMAKE_SOURCE_DIR}/core/lib/namesvc/include
)
target_link_libraries(bharat_sdk_mobile PRIVATE
    bharat_user_buildopts
    bharat_libcmin
    bharatc
    bharat_freestanding
    bharat_libipc
    bharat_libnamesvc
)
if(COMMAND bharat_configure_userspace_library)
    bharat_configure_userspace_library(bharat_sdk_mobile)
endif()
