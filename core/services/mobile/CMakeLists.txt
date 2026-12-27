cmake_minimum_required(VERSION 3.20)
project(BharatOS_Services_Mobile C)

add_executable(mobile_telephony
    main.c
    sim_cellular_service.c
    telephony_service_ipc.c
    ${CMAKE_SOURCE_DIR}/core/drivers/modem/modem_backend.c
)

target_include_directories(mobile_telephony PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/interface/contracts/mobile
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/core/lib/include
    ${CMAKE_SOURCE_DIR}/core/lib/ipc/include
    ${CMAKE_SOURCE_DIR}/core/lib/namesvc/include
)

target_link_libraries(mobile_telephony PRIVATE
    bharat_user_buildopts
    bharat_libcmin
    bharatc
    bharat_freestanding
    bharat_libruntime
    bharat_libipc
    bharat_libcap_base
    bharat_libnamesvc
)

bharat_configure_userspace_binary(mobile_telephony)
