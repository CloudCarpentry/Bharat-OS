# Minimal fbui target definition
add_library(fbui STATIC
    core/fb_render.c
    core/fb_events.c
    widgets/fb_widgets.c
    input/fbui_input_bridge.c
)
target_include_directories(fbui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_include_directories(fbui PRIVATE
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/drivers/input/include
    ${CMAKE_SOURCE_DIR}/core/drivers/input/virtio_input
    ${CMAKE_SOURCE_DIR}/core/drivers/virtio/core
    ${CMAKE_SOURCE_DIR}/core/drivers/virtio/pci
    ${CMAKE_SOURCE_DIR}/core/services/device/inputmgr/include
)
# Depend narrowly on the user library context
target_link_libraries(fbui PUBLIC bharat_user_buildopts bharat_freestanding)

# Programs that need fractions link this one as well.
add_library(fbui_fraction STATIC EXCLUDE_FROM_ALL widgets/fb_widgets_fraction.c)
target_link_libraries(fbui_fraction PUBLIC fbui)
