cmake_minimum_required(VERSION 3.20)

# Simulated read-only meter. It exchanges encoded Modbus RTU frames over IPC.
add_executable(energy_meter_simulator
    main.c
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/src/freestanding_string.c
)
target_link_libraries(energy_meter_simulator PRIVATE bharat_user_buildopts bharat_freestanding
    bharat_syscall bharatlibc_headers bharatos_stack_modbus)
target_include_directories(energy_meter_simulator PRIVATE
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/lib/runtime/include
    ${CMAKE_SOURCE_DIR}/core/lib/vm/include
    ${CMAKE_SOURCE_DIR}/core/stacks/include
)
bharat_configure_userspace_binary(energy_meter_simulator NO_CRT0)
target_link_options(energy_meter_simulator PRIVATE -static)
if(ARCH STREQUAL "riscv32")
    find_program(BHARAT_RISCV32_GCC riscv64-unknown-elf-gcc)
    if(BHARAT_RISCV32_GCC)
        execute_process(COMMAND ${BHARAT_RISCV32_GCC} -march=rv32imafdc -mabi=ilp32d -print-libgcc-file-name
                        OUTPUT_VARIABLE BHARAT_RISCV32_LIBGCC OUTPUT_STRIP_TRAILING_WHITESPACE)
        if(BHARAT_RISCV32_LIBGCC)
            target_link_libraries(energy_meter_simulator PRIVATE ${BHARAT_RISCV32_LIBGCC})
        endif()
    endif()
elseif(ARCH STREQUAL "arm32")
    find_program(BHARAT_ARM32_GCC arm-none-eabi-gcc)
    if(BHARAT_ARM32_GCC)
        execute_process(COMMAND ${BHARAT_ARM32_GCC} -print-libgcc-file-name
                        OUTPUT_VARIABLE BHARAT_ARM32_LIBGCC OUTPUT_STRIP_TRAILING_WHITESPACE)
        if(BHARAT_ARM32_LIBGCC)
            target_link_libraries(energy_meter_simulator PRIVATE ${BHARAT_ARM32_LIBGCC})
        endif()
    endif()
endif()
