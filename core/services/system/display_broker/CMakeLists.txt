cmake_minimum_required(VERSION 3.20)
project(BharatOS_System_DisplayBroker C)

add_executable(display_broker main.c broker.c windows.c keyboard.c paint.c
    ${CMAKE_SOURCE_DIR}/core/drivers/display/virtio_gpu/virtio_gpu_queue.c)
target_include_directories(display_broker PRIVATE
    ${CMAKE_SOURCE_DIR}/core/drivers/display/virtio_gpu)
target_link_libraries(display_broker PRIVATE
    bharat_user_buildopts
    bharat_freestanding
    bharat_libruntime
    bharat_libipc
    bharat_libcap_base
    bharat_libnamesvc
    bharat_libvm
    bharat_ui_tokens
)

bharat_configure_userspace_binary(display_broker)
