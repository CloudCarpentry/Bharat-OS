cmake_minimum_required(VERSION 3.20)

# The commands of the system shell, which answers here without a console service
set(SYSTEM_SHELL ${CMAKE_SOURCE_DIR}/core/services/system/shell)

add_executable(terminal
    main.c
    terminal_commands.c
    ${SYSTEM_SHELL}/src/shell_auth.c
    ${SYSTEM_SHELL}/src/shell_dispatch.c
    ${SYSTEM_SHELL}/src/shell_parser.c
    ${SYSTEM_SHELL}/src/shell_session.c
    ${SYSTEM_SHELL}/src/commands/shell_commands.c
)
target_include_directories(terminal PRIVATE ${SYSTEM_SHELL}/include)
target_link_libraries(terminal PRIVATE
    bharat_ui_lvgl_core
    bharat_libsysteminfo
    bharat_user_buildopts
    bharat_libruntime
    bharat_libipc
    bharat_libnamesvc
    bharatc
    bharat_freestanding
)
bharat_configure_userspace_binary(terminal)
