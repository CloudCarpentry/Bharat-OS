add_library(bharat_libvm STATIC src/vm_client.c)

target_include_directories(bharat_libvm PUBLIC include ${CMAKE_SOURCE_DIR}/interface/include)
target_link_libraries(bharat_libvm PUBLIC ipc bharat_libnamesvc PRIVATE bharat_freestanding runtime)
bharat_configure_userspace_library(bharat_libvm)
