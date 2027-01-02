cmake_minimum_required(VERSION 3.20)
project(netstack C)

set(NETSTACK_SRC
    src/arp.c
    src/checksum.c
    src/driver_virtio_adapter.c
    src/ethernet.c
    src/icmp.c
    src/icmpv6.c
    src/ipv4.c
    src/ipv6.c
    src/ipv6_route.c
    src/ipv6_udp.c
    src/ndp.c
    src/loopback.c
    src/main.c
    src/netbuf.c
    src/netstack_services.c
    src/netstack_auth.c
    src/netstack_ipc.c
    src/netstack_runtime.c
    src/netstack_transfer.c
    src/netstack_transport.c
    src/socket_table.c
    src/tcp.c
    src/udp.c
    ${CMAKE_SOURCE_DIR}/core/lib/net/src/dhcp_client.c
    ${CMAKE_SOURCE_DIR}/core/lib/net/src/dns_client.c
    ${CMAKE_SOURCE_DIR}/core/lib/net/src/netif.c
)
add_executable(netstack ${NETSTACK_SRC})
target_link_libraries(netstack PRIVATE bharat_user_buildopts bharat_freestanding bharat_libpacket bharat_libcmin bharat_libruntime bharat_version_api bharatc)

if(NOT BHARAT_LEGACY_SUBSYS_LAYOUT)
    target_link_libraries(netstack PRIVATE bharatos_stack_network)
endif()

bharat_register_component(
    TARGET netstack
    KIND "service"
    VERSION "${BHARAT_SVC_NETSTACK_VERSION}"
    IFACE_VERSION "${BHARAT_SVC_NETSTACK_IFACE}"
    CHANNEL "${BHARAT_SVC_NETSTACK_CHANNEL}"
)

target_include_directories(netstack PRIVATE ../../lib/packet/include ../../lib/net/include ../../include ${CMAKE_SOURCE_DIR}/interface/include ${CMAKE_SOURCE_DIR}/core/lib/cap/include ${CMAKE_SOURCE_DIR}/core/lib/ipc/include ${CMAKE_SOURCE_DIR}/core/lib/runtime/include ${CMAKE_SOURCE_DIR}/core/lib/include ${CMAKE_SOURCE_DIR}/core/lib/namesvc/include)
target_compile_options(netstack PRIVATE -Wall -ffreestanding -nostdlib )
target_link_options(netstack PRIVATE -nostdlib)
# Link against necessary system primitives/stubs here in the future

bharat_configure_userspace_binary(netstack NO_CRT0)
