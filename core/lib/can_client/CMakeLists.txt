add_library(bharat_libcan_client STATIC
    src/can_client.c
    src/can_client_native_ipc.c
)

add_library(libcan_client ALIAS bharat_libcan_client)

target_include_directories(bharat_libcan_client PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/core/stacks/include
    ${CMAKE_SOURCE_DIR}/interface/include
)

target_link_libraries(bharat_libcan_client PUBLIC bharat_freestanding)
bharat_configure_userspace_library(bharat_libcan_client)
