# Artwork and colours from delivery/assets, converted at build time (ADR-035).
#
# bharat_ui_tokens  headers with the theme colours and text styles, and with the letters for
#                   window titles, for every configuration
# bharat_ui_images  pictures; exists only when the display tier is above 0

set(_BHARAT_ASSET_TOOL "${CMAKE_SOURCE_DIR}/tools/assets/compile_assets.py")
set(_BHARAT_ASSET_DIR "${CMAKE_BINARY_DIR}/generated/ui/images")

if(BHARAT_UI_LVGL)
    set(BHARAT_UI_ASSET_TIER 2)
elseif(BHARAT_ENABLE_SERVICE_BOOT_DISPLAYD OR BHARAT_BUILD_HOST_TESTS)
    set(BHARAT_UI_ASSET_TIER 1)
else()
    set(BHARAT_UI_ASSET_TIER 0)
endif()

file(GLOB _bharat_artwork_files CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/delivery/assets/branding/*/*.svg"
    "${CMAKE_SOURCE_DIR}/delivery/assets/icons/*/*.svg"
    "${CMAKE_SOURCE_DIR}/delivery/assets/themes/*.json"
    "${CMAKE_SOURCE_DIR}/tools/assets/*.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    ${_bharat_artwork_files}
    "${CMAKE_SOURCE_DIR}/delivery/assets/asset-manifest.json"
)

execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${_BHARAT_ASSET_TOOL}" theme
            --output "${CMAKE_BINARY_DIR}/generated/include/bharat/ui/theme_tokens.h"
    RESULT_VARIABLE _bharat_asset_result
)
if(NOT _bharat_asset_result EQUAL 0)
    message(FATAL_ERROR "The theme colours in delivery/assets/themes are not valid.")
endif()
# The letters for the titles of windows (tools/assets/generate_title_font.py)
set(_bharat_title_font "${CMAKE_SOURCE_DIR}/third_party/lvgl/upstream/src/font/lv_font_montserrat_14.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_bharat_title_font}")
execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/assets/generate_title_font.py"
            --font "${_bharat_title_font}"
            --output "${CMAKE_BINARY_DIR}/generated/include/bharat/ui/title_font.h"
    COMMAND_ERROR_IS_FATAL ANY
)
add_library(bharat_ui_tokens INTERFACE)
target_include_directories(bharat_ui_tokens INTERFACE "${CMAKE_BINARY_DIR}/generated/include")

message(STATUS "UI pictures: display tier ${BHARAT_UI_ASSET_TIER}")
if(BHARAT_UI_ASSET_TIER GREATER 0)
    execute_process(
        COMMAND "${Python3_EXECUTABLE}" "${_BHARAT_ASSET_TOOL}" images
                --tier ${BHARAT_UI_ASSET_TIER} --output-dir "${_BHARAT_ASSET_DIR}"
        RESULT_VARIABLE _bharat_asset_result
    )
    if(NOT _bharat_asset_result EQUAL 0)
        message(FATAL_ERROR "The artwork in delivery/assets could not be converted.")
    endif()
    # One file for each picture, so that the linker takes only the pictures that a program uses.
    file(GLOB _bharat_image_sources "${_BHARAT_ASSET_DIR}/bh_image_*.c")
    add_library(bharat_ui_images STATIC ${_bharat_image_sources})
    target_include_directories(bharat_ui_images PUBLIC
        "${CMAKE_SOURCE_DIR}/interface/include" "${_BHARAT_ASSET_DIR}")
    if(BHARAT_UI_LVGL)
        # Only the types of LVGL. Linking bharat_ui_lvgl_core here would make a cycle.
        set(_bharat_lvgl_adapter "${CMAKE_SOURCE_DIR}/core/stacks/ui/adapters/lvgl")
        set(_bharat_lvgl "${CMAKE_SOURCE_DIR}/third_party/lvgl/upstream")
        target_include_directories(bharat_ui_images PUBLIC
            "${_bharat_lvgl}" "${_bharat_lvgl}/src" "${_bharat_lvgl_adapter}/include")
        target_compile_definitions(bharat_ui_images PUBLIC
            "LV_CONF_PATH=\"${_bharat_lvgl_adapter}/config/lv_conf_bharat.h\"")
    endif()
    # Take the compile options only: the link options of bharat_freestanding would break host tests.
    target_compile_options(bharat_ui_images PRIVATE
        $<TARGET_PROPERTY:bharat_user_buildopts,INTERFACE_COMPILE_OPTIONS>)
    # Pictures hold pointers, so position independent programs need this. It suits the others too.
    set_target_properties(bharat_ui_images PROPERTIES POSITION_INDEPENDENT_CODE ON)
else()
    # Targets can share a build directory, so an earlier target may have left pictures here.
    file(REMOVE_RECURSE "${_BHARAT_ASSET_DIR}")
endif()
