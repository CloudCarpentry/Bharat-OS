cmake_minimum_required(VERSION 3.20)

add_executable(gui_showcase
    main.c
)

target_include_directories(gui_showcase PRIVATE
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/stacks/ui/adapters/lvgl/include
    ${CMAKE_SOURCE_DIR}/experience/shell
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/lib/ipc/include
    ${CMAKE_SOURCE_DIR}/core/lib/namesvc/include
    ${CMAKE_SOURCE_DIR}/third_party/lvgl/upstream
    ${CMAKE_SOURCE_DIR}/third_party/lvgl/upstream/src
)

target_link_libraries(gui_showcase PRIVATE
    bharat_ui_lvgl_core
    bharat_ui_display_client
    bharat_libsysteminfo
    bharat_user_buildopts
    bharat_libcmin
    bharat_libruntime
    bharat_libipc
    bharat_libnamesvc
    bharatc
    bharat_freestanding
)

target_compile_definitions(gui_showcase PRIVATE
    LV_CONF_INCLUDE_SIMPLE=1
    BHARAT_GUI_PROFILE="${BHARAT_DEVICE_PROFILE}"
    BHARAT_GUI_VERSION="${CMAKE_PROJECT_VERSION}"
    $<$<BOOL:${BHARAT_PROFILE_MPU_ONLY}>:BHARAT_GUI_MPU_ONLY>
    # Set by tools/build/service_graph.py. Only then the image has the programs for the menu.
    $<$<STREQUAL:${BHARAT_GUI_LEVEL},windows>:BHARAT_GUI_WINDOWS>
    "LV_CONF_PATH=\"${CMAKE_SOURCE_DIR}/core/stacks/ui/adapters/lvgl/config/lv_conf_bharat.h\""
)

if("${BHARAT_DEVICE_PROFILE}" STREQUAL "MOBILE")
    target_sources(gui_showcase PRIVATE
        ${CMAKE_SOURCE_DIR}/experience/mobile/ui/mobile_ui.c
    )
    target_include_directories(gui_showcase PRIVATE
        ${CMAKE_SOURCE_DIR}/experience/mobile/ui
        ${CMAKE_SOURCE_DIR}/interface/sdk/mobile
        ${CMAKE_SOURCE_DIR}/interface/sdk/power
        ${CMAKE_SOURCE_DIR}/interface/contracts/mobile
        ${CMAKE_SOURCE_DIR}/interface/contracts/power
    )
    target_link_libraries(gui_showcase PRIVATE
        bharat_sdk_mobile
        bharat_sdk_power
    )
    target_compile_definitions(gui_showcase PRIVATE BHARAT_MOBILE_UI_ENABLED=1)
endif()

# Macro for BharatOS binaries (mocked for cmake targets if required)
if(COMMAND bharat_configure_userspace_binary)
    bharat_configure_userspace_binary(gui_showcase)
endif()
