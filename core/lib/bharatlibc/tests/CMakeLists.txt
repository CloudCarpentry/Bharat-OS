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
    add_executable(bharatlibc_${name} host/${name}.c ${ARGN})
    target_compile_options(bharatlibc_${name} PRIVATE -Wall -Wextra -fno-builtin -UNDEBUG)
    target_link_libraries(bharatlibc_${name} PRIVATE bharatlibc_host bharatlibc_reference)
    add_test(NAME bharatlibc_${name} COMMAND bharatlibc_${name})
    set_tests_properties(bharatlibc_${name} PROPERTIES TIMEOUT 60 LABELS "libc;unit;libc")
endfunction()

add_bh_test(test_string)
add_bh_test(test_stdlib)
add_bh_test(test_printf)
add_bh_test(test_stdio)
add_bh_test(test_malloc)
add_bh_test(test_bsys_backend)
add_bh_test(test_runtime_capability_match)
add_bh_test(test_runtime_capability_rejection)
add_bh_test(test_build_info)
add_bh_test(test_posix_phase_a)

# The backend of native programs on an imitation of the kernel. It needs the UAPI.
if(BHARATLIBC_BACKEND STREQUAL "BHARAT")
    add_bh_test(test_native_backend ../src/backends/bharat/bharat_backend.c)
    target_compile_definitions(bharatlibc_test_native_backend PRIVATE
        bh_libc_default_backend=bh_libc_native_backend)
    target_include_directories(bharatlibc_test_native_backend PRIVATE ${BHARATLIBC_UAPI_ROOT})
endif()
