cmake_minimum_required(VERSION 3.20)

add_executable(monitor main.c)
target_link_libraries(monitor PRIVATE
    bharat_ui_lvgl_core
    bharat_libsysteminfo
    bharat_user_buildopts
    bharat_libruntime
    bharat_libipc
    bharat_libnamesvc
    bharatc
    bharat_freestanding
)
bharat_configure_userspace_binary(monitor)
