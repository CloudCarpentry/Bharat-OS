#include <stdio.h>
#include <assert.h>
#include <string.h>

#include "address_table.h"

int main() {
    printf("Running netmgr_addr_remove tests...\n");

    netmgr_addr_table_init();

    net_if_id_t test_if_id = 1;
    net_af_t test_af = NET_AF_INET;
    uint8_t test_addr[4] = {192, 168, 1, 100};
    uint8_t test_prefix = 24;

    // Test 1: Remove an existing address (Happy path)
    assert(netmgr_addr_add(test_if_id, test_af, test_addr, test_prefix) == NETMGR_STATUS_OK);
    assert(netmgr_addr_get(test_if_id, test_af, test_addr, test_prefix) != NULL);
    assert(netmgr_addr_remove(test_if_id, test_af, test_addr, test_prefix) == NETMGR_STATUS_OK);
    assert(netmgr_addr_get(test_if_id, test_af, test_addr, test_prefix) == NULL);

    // Test 2: Remove a non-existent address
    uint8_t wrong_addr[4] = {10, 0, 0, 1};
    assert(netmgr_addr_remove(test_if_id, test_af, wrong_addr, test_prefix) == NETMGR_STATUS_ERR_NOTFOUND);

    // Test 3: Remove with invalid parameters
    assert(netmgr_addr_remove(NET_IF_ID_INVALID, test_af, test_addr, test_prefix) == NETMGR_STATUS_ERR_NOTFOUND);
    assert(netmgr_addr_remove(test_if_id, NET_AF_UNSPEC, test_addr, test_prefix) == NETMGR_STATUS_ERR_NOTFOUND);
    assert(netmgr_addr_remove(test_if_id, test_af, NULL, test_prefix) == NETMGR_STATUS_ERR_NOTFOUND);

    // Test 4: Flush all addresses owned by one interface.
    netmgr_addr_table_init();
    uint8_t addr1[4] = {10, 0, 0, 1};
    uint8_t addr2[4] = {10, 0, 0, 2};
    assert(netmgr_addr_add(1, NET_AF_INET, addr1, 24) == NETMGR_STATUS_OK);
    assert(netmgr_addr_add(2, NET_AF_INET, addr2, 24) == NETMGR_STATUS_OK);
    assert(netmgr_addr_flush_iface(NET_IF_ID_INVALID) == NETMGR_STATUS_ERR_INVAL);
    assert(netmgr_addr_flush_iface(1) == NETMGR_STATUS_OK);
    assert(netmgr_addr_get(1, NET_AF_INET, addr1, 24) == NULL);
    assert(netmgr_addr_get(2, NET_AF_INET, addr2, 24) != NULL);
    assert(netmgr_addr_flush_iface(2) == NETMGR_STATUS_OK);
    assert(netmgr_addr_get(2, NET_AF_INET, addr2, 24) == NULL);

    printf("All netmgr_addr_remove tests passed!\n");
    return 0;
}
