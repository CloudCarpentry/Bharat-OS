# SPDX-License-Identifier: MIT
# The Bharat-OS shell as a program for the developer's computer. This is a project of its own,
# because it needs the host compiler and none of the kernel:
#
#   cmake -S tools/ui_simulator -B build/ui_simulator && cmake --build build/ui_simulator
#
# Without SDL2 it still builds, but only takes screenshots.
cmake_minimum_required(VERSION 3.20)
project(bharat_ui_simulator C)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON)

get_filename_component(REPO "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(LVGL "${REPO}/third_party/lvgl/upstream")
set(GENERATED "${CMAKE_BINARY_DIR}/generated")
find_package(Python3 REQUIRED COMPONENTS Interpreter)

# ---- pictures and colours, with the same tool as the real build ----
set(ASSET_TOOL "${REPO}/tools/assets/compile_assets.py")
file(GLOB ASSET_FILES CONFIGURE_DEPENDS
    "${REPO}/delivery/assets/branding/*/*.svg" "${REPO}/delivery/assets/icons/*/*.svg"
    "${REPO}/delivery/assets/themes/*.json" "${REPO}/delivery/assets/asset-manifest.json"
    "${REPO}/tools/assets/*.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${ASSET_FILES})
execute_process(COMMAND "${Python3_EXECUTABLE}" "${ASSET_TOOL}" theme
    --output "${GENERATED}/bharat/ui/theme_tokens.h" COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${Python3_EXECUTABLE}" "${ASSET_TOOL}" images --tier 2
    --output-dir "${GENERATED}" COMMAND_ERROR_IS_FATAL ANY)
file(GLOB IMAGE_SOURCES "${GENERATED}/bh_image_*.c")

# ---- LVGL and the shell, from the same sources as the real system ----
file(GLOB_RECURSE LVGL_SOURCES CONFIGURE_DEPENDS "${LVGL}/src/*.c")
add_library(simulated_ui STATIC
    ${LVGL_SOURCES}
    ${IMAGE_SOURCES}
    "${REPO}/core/stacks/ui/components/components.c"
    "${REPO}/core/stacks/ui/lcd/tiny_ui.c"
    "${REPO}/core/stacks/ui/theme/default_theme.c"
    "${REPO}/experience/shell/shell_layout.c"
    "${REPO}/experience/shell/shell_model.c"
    "${REPO}/experience/shell/shell_taskbar.c"
    "${REPO}/experience/shell/shell_ui.c"
    simulator.c
    simulated_data.c
    simulated_windows.c
    profiles.c
    png.c
)
target_include_directories(simulated_ui PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${GENERATED}"
    "${REPO}/interface/include"
    "${REPO}/experience/shell"
    "${REPO}/core/stacks/ui/components/include"
    "${REPO}/core/stacks/ui/adapters/lvgl/config"
    "${LVGL}" "${LVGL}/src"
)
target_compile_definitions(simulated_ui PUBLIC
    "LV_CONF_PATH=\"${CMAKE_CURRENT_SOURCE_DIR}/lv_conf_simulator.h\"")

add_executable(bharat_ui_simulator main.c)
target_link_libraries(bharat_ui_simulator PRIVATE simulated_ui)

add_executable(test_shell_interaction "${REPO}/quality/tests/ui/test_shell_interaction.c")
target_link_libraries(test_shell_interaction PRIVATE simulated_ui)

# The input adapter of the real system. The simulator itself reads the window instead.
add_executable(test_input_adapter "${REPO}/quality/tests/ui/test_input_adapter.c"
    "${REPO}/core/stacks/ui/adapters/lvgl/src/lvgl_input_adapter.c"
    "${REPO}/core/stacks/ui/adapters/lvgl/src/lvgl_gestures.c")
target_include_directories(test_input_adapter PRIVATE "${REPO}/core/stacks/ui/adapters/lvgl/include"
    "${REPO}/core/stacks/ui/display_client/include")
target_link_libraries(test_input_adapter PRIVATE simulated_ui)

if(MSVC)
    message(FATAL_ERROR "Use GCC or Clang. On Windows, MSYS2 and WSL both have them.")
endif()
foreach(source IN ITEMS components/components.c lcd/tiny_ui.c theme/default_theme.c)
    set_property(SOURCE "${REPO}/core/stacks/ui/${source}" APPEND PROPERTY COMPILE_OPTIONS -Wall -Wextra)
endforeach()
foreach(source IN ITEMS shell_layout.c shell_model.c shell_taskbar.c shell_ui.c)
    set_property(SOURCE "${REPO}/experience/shell/${source}" APPEND PROPERTY COMPILE_OPTIONS -Wall -Wextra)
endforeach()
set_property(SOURCE simulator.c simulated_data.c simulated_windows.c profiles.c png.c window.c main.c
    APPEND PROPERTY COMPILE_OPTIONS -Wall -Wextra)

# ---- the window ----
find_package(SDL2 QUIET)
if(SDL2_FOUND)
    target_sources(bharat_ui_simulator PRIVATE window.c)
    target_compile_definitions(bharat_ui_simulator PRIVATE BH_SIM_WINDOW)
    if(TARGET SDL2::SDL2)
        target_link_libraries(bharat_ui_simulator PRIVATE SDL2::SDL2)
    else()
        target_include_directories(bharat_ui_simulator PRIVATE ${SDL2_INCLUDE_DIRS})
        target_link_libraries(bharat_ui_simulator PRIVATE ${SDL2_LIBRARIES})
    endif()
else()
    message(STATUS "SDL2 was not found: building without a window, for screenshots only.")
endif()

enable_testing()
add_test(NAME shell_interaction COMMAND test_shell_interaction)
add_test(NAME input_adapter COMMAND test_input_adapter)
add_test(NAME screens COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/check_screens.py"
    --simulator $<TARGET_FILE:bharat_ui_simulator> --output "${CMAKE_BINARY_DIR}/screens")
