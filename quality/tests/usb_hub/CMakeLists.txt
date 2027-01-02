cmake_minimum_required(VERSION 3.20)
project(bh_usb_hub_tests LANGUAGES C)

enable_testing()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(BH_USB_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)
option(BH_USB_ENABLE_SANITIZERS "Enable ASan and UBSan" OFF)

if(BH_USB_ENABLE_SANITIZERS)
    if(NOT CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        message(FATAL_ERROR "requires GCC or Clang")
    endif()
    add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=address,undefined)
endif()

get_filename_component(BH_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
add_subdirectory("${BH_REPO_ROOT}/core/drivers/bus/usb/simulation"
                 "${CMAKE_CURRENT_BINARY_DIR}/bh_usb_sim")
add_subdirectory("${BH_REPO_ROOT}/core/drivers/bus/usb/hub"
                 "${CMAKE_CURRENT_BINARY_DIR}/bh_usb_hub")

add_library(bh_usb_hub_test_fixtures STATIC
    "${BH_REPO_ROOT}/quality/tests/usb_enumeration/fixtures/usb_test_fixtures.c"
)
target_include_directories(bh_usb_hub_test_fixtures PUBLIC
    "${BH_REPO_ROOT}/quality/tests/usb_enumeration/fixtures"
)
target_link_libraries(bh_usb_hub_test_fixtures PUBLIC bh_usb_virtual_hcd)

set(BH_USB_HUB_TEST_TARGETS
    test_hub_descriptor
    test_hub_status_bitmap
    test_hub_requests
    test_topology
    test_hotplug
    test_stress
    test_malformed_hub
)

foreach(t IN LISTS BH_USB_HUB_TEST_TARGETS)
    add_executable(${t} "${t}.c")
    target_link_libraries(${t} PRIVATE bh_usb_hub bh_usb_hub_test_fixtures bh_usb_virtual_hcd)
    target_include_directories(${t} PRIVATE
        "${BH_REPO_ROOT}/core/drivers/bus/usb/enumeration"
        "${BH_REPO_ROOT}/core/drivers/bus/usb/descriptor"
        "${BH_REPO_ROOT}/core/drivers/bus/usb/hub"
        "${BH_REPO_ROOT}/quality/tests/usb_enumeration/fixtures"
    )
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${t} PRIVATE
            -UNDEBUG -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
        )
        if(BH_USB_WARNINGS_AS_ERRORS)
            target_compile_options(${t} PRIVATE -Werror)
        endif()
    endif()
    add_test(NAME ${t} COMMAND ${t})
endforeach()
