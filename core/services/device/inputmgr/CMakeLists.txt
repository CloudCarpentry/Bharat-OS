cmake_minimum_required(VERSION 3.20)

add_library(inputmgr STATIC
    inputmgr.c
)

target_include_directories(inputmgr PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    ${CMAKE_SOURCE_DIR}/interface/uapi
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/drivers/input/include
)

target_link_libraries(inputmgr PRIVATE bharat_user_buildopts bharat_freestanding)
bharat_configure_userspace_library(inputmgr)

# The program that owns the input devices of the desktop
add_executable(input_service
    main.c
    service.c
    ${CMAKE_SOURCE_DIR}/core/drivers/input/virtio_input/virtio_input_queue.c
)
target_include_directories(input_service PRIVATE
    ${CMAKE_SOURCE_DIR}/core/drivers/input/virtio_input
    ${CMAKE_SOURCE_DIR}/core/lib/include
)
target_link_libraries(input_service PRIVATE
    inputmgr
    bharat_user_buildopts
    bharat_freestanding
    bharat_libruntime
    bharat_libipc
    bharat_libcap_base
    bharat_libnamesvc
    bharat_libvm
)
bharat_configure_userspace_binary(input_service)
