cmake_minimum_required(VERSION 3.20)
project(BharatOS_Personalities C ASM)

add_subdirectory(runtime)
add_subdirectory(native)

# The kernel takes the Linux layer in only with the second switch, and without it has no room in
# its threads for what the layer keeps there
if(BHARAT_ENABLE_SUBSYS_LINUX AND BHARAT_ENABLE_COMPAT_LINUX)
    add_subdirectory(abi/linux)
    add_subdirectory(compat/linux)
endif()

if(BHARAT_ENABLE_SUBSYS_WINDOWS)
    add_subdirectory(abi/windows)
    add_subdirectory(compat/windows)
endif()

if(BHARAT_ENABLE_SUBSYS_ANDROID)
    add_subdirectory(compat/android)
endif()

if(BHARAT_ENABLE_SUBSYS_AUTOMOTIVE)
    add_subdirectory(domain/automotive)
endif()

add_library(bharatos_personalities INTERFACE)

if(BHARAT_ENABLE_PERSONALITIES)
    target_link_libraries(bharatos_personalities INTERFACE
        bharatos_personality_runtime
        bharatos_personality_native
    )
endif()

if(BHARAT_ENABLE_SUBSYS_LINUX AND BHARAT_ENABLE_COMPAT_LINUX)
    target_link_libraries(bharatos_personalities INTERFACE bharatos_personality_linux bharatos_personality_abi_linux)
endif()

if(BHARAT_ENABLE_SUBSYS_ANDROID)
    target_link_libraries(bharatos_personalities INTERFACE bharatos_personality_android)
endif()

if(BHARAT_ENABLE_SUBSYS_WINDOWS)
    target_link_libraries(bharatos_personalities INTERFACE bharatos_personality_windows bharatos_personality_abi_windows)
endif()

if(BHARAT_ENABLE_SUBSYS_AUTOMOTIVE)
    target_link_libraries(bharatos_personalities INTERFACE bharatos_personality_automotive)
endif()
