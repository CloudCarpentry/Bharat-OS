add_library(bharatos_driver_watchdog STATIC i6300esb.c)
target_include_directories(bharatos_driver_watchdog PRIVATE
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/kernel/include
    ${CMAKE_SOURCE_DIR}/core/boot/include)
target_link_libraries(bharatos_driver_watchdog PRIVATE
    bharat_kernel_buildopts bharat_freestanding bharat_generated_includes)
target_compile_options(bharatos_driver_watchdog PRIVATE -ffreestanding -nostdlib -Wall)
