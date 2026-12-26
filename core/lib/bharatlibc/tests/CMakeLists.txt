# tests/CMakeLists.txt

# Register Python script tests if python is available and meta-tests are enabled
if(BHARATLIBC_ENABLE_META_TESTS)
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(
            NAME bharatlibc_test_public_header_self_containment
            COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/../tools/check_public_headers.py" --build-dir "${CMAKE_CURRENT_BINARY_DIR}/.."
        )
        set_tests_properties(bharatlibc_test_public_header_self_containment PROPERTIES
            TIMEOUT 60
            LABELS "libc;architecture;static"
        )

        add_test(
            NAME bharatlibc_test_no_private_kernel_headers
            COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/../tools/check_elf_isolation.py"
        )
        set_tests_properties(bharatlibc_test_no_private_kernel_headers PROPERTIES
            TIMEOUT 30
            LABELS "libc;architecture;static"
        )

        add_test(
            NAME bharatlibc_test_posix_subset_contract
            COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/contracts/test_posix_subset_contract.py"
        )
        set_tests_properties(bharatlibc_test_posix_subset_contract PROPERTIES
            TIMEOUT 30
            LABELS "libc;architecture;contract;static"
        )

        add_test(
            NAME bharatlibc_test_standalone_relocation
            COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/relocation/test_standalone_relocation.py"
        )
        set_tests_properties(bharatlibc_test_standalone_relocation PROPERTIES
            TIMEOUT 180
            LABELS "libc;integration;relocation;slow"
        )
    endif()
endif()

# reference.c is the C library of Linux, for comparison
find_package(Threads REQUIRED)
add_library(bharatlibc_reference STATIC host/reference.c)
target_link_libraries(bharatlibc_reference PRIVATE Threads::Threads)

function(add_bh_test name)
    add_executable(${name} ${ARGN})
    target_compile_options(${name} PRIVATE -Wall -Wextra -fno-builtin -UNDEBUG)
    target_link_libraries(${name} PRIVATE bharatlibc_host bharatlibc_reference)
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES TIMEOUT 60 LABELS "libc;unit")
endfunction()

add_bh_test(bharatlibc_test_string host/test_string.c)
add_bh_test(bharatlibc_test_stdlib host/test_stdlib.c)
add_bh_test(bharatlibc_test_printf host/test_printf.c)
add_bh_test(bharatlibc_test_stdio host/test_stdio.c)
add_bh_test(bharatlibc_test_malloc host/test_malloc.c)
add_bh_test(bharatlibc_test_bsys_backend host/test_bsys_backend.c)
add_bh_test(bharatlibc_test_runtime_capability_match host/test_runtime_capability_match.c)
add_bh_test(bharatlibc_test_runtime_capability_rejection host/test_runtime_capability_rejection.c)
add_bh_test(bharatlibc_test_build_info host/test_build_info.c)
add_bh_test(bharatlibc_test_posix_phase_a host/test_posix_phase_a.c)

# The backend of native programs on an imitation of the kernel. It needs the UAPI.
if(BHARATLIBC_BACKEND STREQUAL "BHARAT")
    add_bh_test(bharatlibc_test_native_backend host/test_native_backend.c ../src/backends/bharat/bharat_backend.c)
    target_compile_definitions(bharatlibc_test_native_backend PRIVATE
        bh_libc_default_backend=bh_libc_native_backend)
    target_include_directories(bharatlibc_test_native_backend PRIVATE ${BHARATLIBC_UAPI_ROOT})
endif()
