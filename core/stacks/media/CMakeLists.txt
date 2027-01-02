cmake_minimum_required(VERSION 3.20)

option(BHARAT_BUILD_HEADLESS_COMPOSITOR "Build headless compositor test backend" OFF)

add_library(bharat_compositor_core STATIC
    compositor/compositor_core.c
)
target_include_directories(bharat_compositor_core PUBLIC
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_CURRENT_SOURCE_DIR}/compositor
)
target_link_libraries(bharat_compositor_core PUBLIC bharat_freestanding)

add_library(bharat_media_player STATIC
    player/native_player.c
)
target_include_directories(bharat_media_player PUBLIC
    ${CMAKE_SOURCE_DIR}/core/stacks/include
)
target_link_libraries(bharat_media_player PUBLIC bharat_freestanding)

# BH-MEDIA-P1-003A portable PCM/WAV audio foundation.
option(BHARAT_AUDIO_ENABLE_MIX "Build fixed-point PCM mixing" ON)
option(BHARAT_AUDIO_ENABLE_RESAMPLE "Build linear PCM sample-rate conversion" ON)

add_library(bharat_audio STATIC
    audio/bh_pcm.c
    audio/bh_wav.c
    audio/bh_audio_sink.c
    audio/bh_audio_playback.c
)
target_include_directories(bharat_audio PUBLIC
    ${CMAKE_SOURCE_DIR}/core/stacks/include
)
target_link_libraries(bharat_audio PUBLIC bharat_freestanding)
if(NOT BHARAT_AUDIO_ENABLE_MIX)
    target_compile_definitions(bharat_audio PUBLIC BH_AUDIO_ENABLE_MIX=0)
endif()
if(NOT BHARAT_AUDIO_ENABLE_RESAMPLE)
    target_compile_definitions(bharat_audio PUBLIC BH_AUDIO_ENABLE_RESAMPLE=0)
endif()

if(BHARAT_BUILD_HEADLESS_COMPOSITOR)
    add_library(bharat_headless_compositor STATIC
        compositor/backends/headless/headless_backend.c
    )
    target_include_directories(bharat_headless_compositor PUBLIC ${CMAKE_SOURCE_DIR}/interface/include  ${CMAKE_SOURCE_DIR}/core/kernel/include
        ${CMAKE_CURRENT_SOURCE_DIR}/compositor/backends/headless
        ${CMAKE_CURRENT_SOURCE_DIR}/compositor
    )
    target_link_libraries(bharat_headless_compositor PUBLIC bharat_compositor_core)
endif()
