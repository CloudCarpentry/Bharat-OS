#include "init_vm_check.h"
#include <stdbool.h>
#include <bharat/runtime/runtime.h>
#include <bharat/vm/client.h>

/* Inside the user range of every build with address translation */
#define CHECK_ADDRESS 0x60000000ULL
#define CHECK_LENGTH 0x3000ULL
#define CHECK_ROUNDS 20U

#define EXPECT(step, condition)                                                        \
    do {                                                                               \
        if (!(condition)) return step;                                                 \
    } while (0)

/* One life of an address space. Returns NULL, or the step that went wrong. */
static const char *check_space(const bh_vm_client_t *client) {
    bh_vm_space_handle_t space = 0;
    bh_vm_region_handle_t region = 0;
    bh_vm_region_handle_t other = 0;
    uint32_t memory = 0;
    bh_vm_query_response_v1_t found = {0};

    EXPECT("MEMORY_CREATE", bh_memory_create(CHECK_LENGTH, &memory) == 0);
    EXPECT("CREATE", bh_vm_space_create(client, BH_VM_PROFILE_MMU, &space) == 0);
    EXPECT("MAP", bh_vm_region_map(client, space, CHECK_ADDRESS, CHECK_LENGTH,
                                   BH_VM_PROT_READ | BH_VM_PROT_WRITE, memory, &region) == 0);
    EXPECT("QUERY", bh_vm_region_query(client, space, region, &found) == 0 &&
                        found.vaddr == CHECK_ADDRESS && found.size == CHECK_LENGTH &&
                        found.protection == (BH_VM_PROT_READ | BH_VM_PROT_WRITE));
    EXPECT("MAP_MORE_THAN_THE_MEMORY",
           bh_vm_region_map(client, space, CHECK_ADDRESS + CHECK_LENGTH, CHECK_LENGTH + 0x1000U,
                            BH_VM_PROT_READ, memory, &other) != 0);
    EXPECT("MAP_AN_ENDPOINT",
           bh_vm_region_map(client, space, CHECK_ADDRESS + CHECK_LENGTH, 0x1000U,
                            BH_VM_PROT_READ, client->lease_send, &other) != 0);
    EXPECT("PROTECT", bh_vm_region_protect(client, space, region, BH_VM_PROT_READ) == 0 &&
                          bh_vm_region_query(client, space, region, &found) == 0 &&
                          found.protection == BH_VM_PROT_READ);
    EXPECT("UNMAP", bh_vm_region_unmap(client, space, region) == 0 &&
                        bh_vm_region_query(client, space, region, &found) != 0);

    /* Taking the memory back must end the mapping, whatever the service does */
    EXPECT("MAP_AGAIN", bh_vm_region_map(client, space, CHECK_ADDRESS, CHECK_LENGTH,
                                         BH_VM_PROT_READ, memory, &region) == 0);
    EXPECT("MEMORY_CLOSE", bh_memory_close(memory) == 0 && bh_memory_close(memory) != 0 &&
                               bh_vm_region_query(client, space, region, &found) != 0);
    EXPECT("DESTROY", bh_vm_space_destroy(client, space) == 0 &&
                          bh_vm_space_destroy(client, space) != 0);
    return NULL;
}

/* More spaces than the service grants to one client, unless it ends them with the lease */
static const char *check_lease(void) {
    for (uint32_t round = 0; round < CHECK_ROUNDS; ++round) {
        bh_vm_client_t client;
        bh_vm_space_handle_t space = 0;
        EXPECT("LEASE_OPEN", bh_vm_client_open(&client) == 0);
        EXPECT("LEASE_CREATE", bh_vm_space_create(&client, BH_VM_PROFILE_MMU, &space) == 0);
        bh_vm_client_close(&client);
    }
    return NULL;
}

void init_check_vm_manager(void) {
    bh_vm_client_t client;
    const char *failed = bh_vm_client_open(&client) == 0 ? NULL : "OPEN";
    /* Often enough to run out of capabilities or memory if a round leaves any behind */
    for (uint32_t round = 0; round < CHECK_ROUNDS && !failed; ++round) {
        failed = check_space(&client);
    }
    bh_vm_client_close(&client);
    if (!failed) failed = check_lease();
    if (!failed) {
        bharat_runtime_log("USER_INIT: VM_CLIENT_OK\n");
        return;
    }
    bharat_runtime_log("USER_INIT: VM_CLIENT_FAILED ");
    bharat_runtime_log(failed);
    bharat_runtime_log("\n");
}
