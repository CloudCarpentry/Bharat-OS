# Installed SDK public-header compilation check.
# Installs to a clean prefix and compiles every installed header using only the
# installed include directory plus the compiler's standard headers.
if(NOT DEFINED SDK_BINARY_DIR OR NOT DEFINED INSTALL_DIR OR NOT DEFINED BUILD_DIR
   OR NOT DEFINED C_COMPILERS)
    message(FATAL_ERROR "check_public_headers requires SDK_BINARY_DIR, INSTALL_DIR, BUILD_DIR and C_COMPILERS")
endif()

set(_install_dir "${INSTALL_DIR}")
set(_build_dir "${BUILD_DIR}")
set(_include_dir "${_install_dir}/include")
file(REMOVE_RECURSE "${_install_dir}" "${_build_dir}")
file(MAKE_DIRECTORY "${_build_dir}")

set(_install_cmd "${CMAKE_COMMAND}" --install "${SDK_BINARY_DIR}" --prefix "${_install_dir}")
if(DEFINED CONFIG AND NOT "${CONFIG}" STREQUAL "")
    list(APPEND _install_cmd --config "${CONFIG}")
endif()
execute_process(COMMAND ${_install_cmd}
    WORKING_DIRECTORY "${_build_dir}"
    RESULT_VARIABLE _install_result
    OUTPUT_VARIABLE _install_out
    ERROR_VARIABLE _install_err)
if(NOT _install_result EQUAL 0)
    message(FATAL_ERROR "Clean SDK installation failed:\n${_install_out}\n${_install_err}")
endif()
if(NOT IS_DIRECTORY "${_include_dir}")
    message(FATAL_ERROR "Installed include directory is missing: ${_include_dir}")
endif()

file(GLOB_RECURSE _headers RELATIVE "${_include_dir}" "${_include_dir}/*.h")
list(SORT _headers)
if(NOT _headers)
    message(FATAL_ERROR "No installed public headers found under ${_include_dir}")
endif()

foreach(_required IN ITEMS bharat/uapi/device/sensor.h bharat/uapi/device/actuator.h bharat/memory/hmem.h)
    if(NOT EXISTS "${_include_dir}/${_required}")
        message(FATAL_ERROR "Approved public header was not installed: ${_required}")
    endif()
endforeach()
foreach(_forbidden IN ITEMS bharat/syscalls.h bharat/runtime/runtime.h thread_user.h bharat/uapi/init/bootstrap.h)
    if(EXISTS "${_include_dir}/${_forbidden}")
        message(FATAL_ERROR "Non-public header must not be installed: ${_forbidden}")
    endif()
endforeach()

# Clear include environment variables so the compiler cannot silently pick up
# the Bharat-OS source tree.
foreach(_env_var IN ITEMS CPATH C_INCLUDE_PATH CPLUS_INCLUDE_PATH INCLUDE OBJC_INCLUDE_PATH)
    unset(ENV{${_env_var}})
endforeach()
set(ENV{LC_ALL} "C")

set(_tus "")
set(_forward_src "${_build_dir}/aggregate_forward.c")
set(_reverse_src "${_build_dir}/aggregate_reverse.c")
file(WRITE "${_forward_src}" "")
file(WRITE "${_reverse_src}" "")

foreach(_header IN LISTS _headers)
    string(REPLACE "/" "_" _name "${_header}")
    string(REPLACE "." "_" _name "${_name}")
    set(_single_src "${_build_dir}/single_${_name}.c")
    # Repeated include checks include guards and repeated definitions.
    file(WRITE "${_single_src}" "#include <${_header}>\n#include <${_header}>\n")
    list(APPEND _tus "${_single_src}")
    file(APPEND "${_forward_src}" "#include <${_header}>\n")
endforeach()
set(_headers_reversed ${_headers})
list(REVERSE _headers_reversed)
foreach(_header IN LISTS _headers_reversed)
    file(APPEND "${_reverse_src}" "#include <${_header}>\n")
endforeach()
list(APPEND _tus "${_forward_src}" "${_reverse_src}")

if(DEFINED ABI_SIZES_SOURCE AND NOT "${ABI_SIZES_SOURCE}" STREQUAL "")
    if(NOT EXISTS "${ABI_SIZES_SOURCE}")
        message(FATAL_ERROR "ABI sizes source is missing: ${ABI_SIZES_SOURCE}")
    endif()
    list(APPEND _tus "${ABI_SIZES_SOURCE}")
endif()

file(REAL_PATH "${_include_dir}" _include_real)

foreach(_compiler IN LISTS C_COMPILERS)
    if("${_compiler}" STREQUAL "")
        continue()
    endif()
    set(_index 0)
    foreach(_tu IN LISTS _tus)
        math(EXPR _index "${_index} + 1")
        set(_obj "${_build_dir}/obj_${_index}.o")
        execute_process(COMMAND "${_compiler}" -std=c11 -Wall -Wextra -Werror
            "-I${_include_dir}" -c "${_tu}" -o "${_obj}"
            WORKING_DIRECTORY "${_build_dir}"
            RESULT_VARIABLE _compile_result
            OUTPUT_VARIABLE _compile_out
            ERROR_VARIABLE _compile_err)
        if(NOT _compile_result EQUAL 0)
            message(FATAL_ERROR
                "Compiler ${_compiler} failed on ${_tu} using only installed includes:\n${_compile_out}\n${_compile_err}")
        endif()

        execute_process(COMMAND "${_compiler}" -std=c11 "-I${_include_dir}" -MM "${_tu}"
            WORKING_DIRECTORY "${_build_dir}"
            RESULT_VARIABLE _dep_result
            OUTPUT_VARIABLE _dep_out
            ERROR_VARIABLE _dep_err)
        if(NOT _dep_result EQUAL 0)
            message(FATAL_ERROR "Dependency scan failed for ${_tu}:\n${_dep_out}\n${_dep_err}")
        endif()
        string(REPLACE "\\\r\n" " " _deps "${_dep_out}")
        string(REPLACE "\\\n" " " _deps "${_deps}")
        string(REPLACE "\r\n" "\n" _deps "${_deps}")
        string(REPLACE "\n" " " _deps "${_deps}")
        string(REGEX REPLACE "^.*\\.(o|c): " "" _dep_text "${_deps}")
        file(REAL_PATH "${_tu}" _tu_real)
        string(REPLACE " " ";" _dep_list "${_dep_text}")
        foreach(_dep IN LISTS _dep_list)
            if("${_dep}" STREQUAL "")
                continue()
            endif()
            if(_dep MATCHES "^\\\\$")
                continue()
            endif()
            get_filename_component(_dep_abs "${_dep}" ABSOLUTE BASE_DIR "${_build_dir}")
            file(REAL_PATH "${_dep_abs}" _dep_real)
            if("${_dep_real}" STREQUAL "${_tu_real}")
                continue()
            endif()
            string(FIND "${_dep_real}" "${_include_real}/" _dep_pos)
            if(NOT _dep_pos EQUAL 0)
                message(FATAL_ERROR
                    "Installed header test for ${_tu} included file outside ${_include_real}: ${_dep_real}")
            endif()
        endforeach()
    endforeach()

    set(_mix_src "${_build_dir}/mixed_backends.c")
    file(WRITE "${_mix_src}" "#include <bharat/types.h>\n")
    execute_process(COMMAND "${_compiler}" -std=c11 -DBHARAT_SDK_BACKEND_HOST=1 -DBHARAT_SDK_BACKEND_NATIVE=1
        "-I${_include_dir}" -c "${_mix_src}" -o "${_build_dir}/mixed_backends.o"
        WORKING_DIRECTORY "${_build_dir}"
        RESULT_VARIABLE _mix_result OUTPUT_VARIABLE _mix_out ERROR_VARIABLE _mix_err)
    if(_mix_result EQUAL 0)
        message(FATAL_ERROR "Installed headers accepted both HOST and NATIVE backend definitions")
    endif()
endforeach()

message(STATUS "Installed SDK headers compiled cleanly: ${_headers}")
