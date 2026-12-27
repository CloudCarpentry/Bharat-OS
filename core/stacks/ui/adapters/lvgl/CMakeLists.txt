# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.20)

option(BHARAT_UI_LVGL "Enable the LVGL adapter and UI core" OFF)

if(BHARAT_UI_LVGL)
    add_library(bharat_ui_lvgl_core STATIC)

    file(GLOB_RECURSE LVGL_SOURCES "${CMAKE_SOURCE_DIR}/third_party/lvgl/upstream/src/*.c")

    target_sources(bharat_ui_lvgl_core PRIVATE
        src/lvgl_display_adapter.c
        src/lvgl_input_adapter.c
        src/lvgl_gestures.c
        src/lvgl_window.c
        src/lvgl_system_info.c
        src/lvgl_tick_adapter.c
        src/lvgl_log_adapter.c
        src/lvgl_memory_adapter.c
        ${CMAKE_SOURCE_DIR}/core/stacks/ui/theme/default_theme.c
        ${CMAKE_SOURCE_DIR}/core/stacks/ui/components/components.c
        ${CMAKE_SOURCE_DIR}/experience/shell/shell_layout.c
        ${CMAKE_SOURCE_DIR}/experience/shell/shell_model.c
        ${CMAKE_SOURCE_DIR}/experience/shell/shell_taskbar.c
        ${CMAKE_SOURCE_DIR}/experience/shell/shell_ui.c
        ${LVGL_SOURCES}
    )

    target_include_directories(bharat_ui_lvgl_core
        PUBLIC include PUBLIC ${CMAKE_SOURCE_DIR}/interface/include
        PUBLIC ${CMAKE_SOURCE_DIR}/experience/shell
        PUBLIC ${CMAKE_SOURCE_DIR}/core/stacks/ui/components/include
        PRIVATE config
        PUBLIC ${CMAKE_SOURCE_DIR}/third_party/lvgl/upstream PUBLIC ${CMAKE_SOURCE_DIR}/third_party/lvgl/upstream/src
    )

    target_compile_definitions(bharat_ui_lvgl_core PUBLIC LV_CONF_INCLUDE_SIMPLE=1)
    target_compile_definitions(bharat_ui_lvgl_core PUBLIC BHARAT_UI_LVGL)
    target_compile_definitions(bharat_ui_lvgl_core PUBLIC "LV_CONF_PATH=\"${CMAKE_SOURCE_DIR}/core/stacks/ui/adapters/lvgl/config/lv_conf_bharat.h\"")
    target_compile_options(bharat_ui_lvgl_core PRIVATE -U__linux__)

    target_link_libraries(bharat_ui_lvgl_core PUBLIC bharat_ui_tokens bharat_ui_images bharat_ui_display_client bharat_libsysteminfo bharat_user_buildopts bharat_libcmin bharat_libruntime bharatc bharat_freestanding)
    if(COMMAND bharat_configure_userspace_library)
        bharat_configure_userspace_library(bharat_ui_lvgl_core)
    endif()
endif()
