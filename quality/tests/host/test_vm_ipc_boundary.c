#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "vm_manager.h"
#include <bharat/uapi/ipc/status.h>

/* The real service between a scripted transport and a scripted kernel. Every
 * capability that the transport hands over must be closed, or kept by a live record. */
#define CAPS 4096U
#define OK BHARAT_IPC_STATUS_OK
#define PERM BHARAT_IPC_STATUS_ERR_PERM
#define NOT_FOUND BHARAT_IPC_STATUS_ERR_NOT_FOUND
#define NO_MEMORY BHARAT_STATUS_ERR_NO_MEMORY
#define ALICE 11U
#define BOB 22U

typedef union {
    bh_vm_create_space_request_v1_t create;
    bh_vm_attach_space_request_v1_t attach;
    bh_vm_destroy_space_request_v1_t destroy;
    bh_vm_map_request_v1_t map;
    bh_vm_unmap_request_v1_t unmap;
    bh_vm_protect_request_v1_t protect;
    bh_vm_query_request_v1_t query;
    uint8_t bytes[128];
} request_t;

static bharat_ipc_msg_header_t incoming;
static request_t payload;
static bh_ipc_receive_envelope_v1_t envelope;
static int32_t receive_status;
static uint64_t receive_timeout;

static bool cap_open[CAPS];
static bool process_dead[CAPS];
static uint64_t cap_names[CAPS]; /* the process, for a process capability */
static uint64_t lent_process;    /* what the next request sends, if not the sender */
static uint32_t next_cap = 1U;
static unsigned replies;
static bharat_ipc_msg_header_t reply;
static union {
    bh_vm_create_space_response_v1_t create;
    bh_vm_map_response_v1_t map;
    bh_vm_query_response_v1_t query;
    uint8_t bytes[128];
} answer;

static unsigned kernel_spaces;
static uint64_t last_space;
static uint32_t mapped_with;
static unsigned kernel_regions;
static bh_vm_kernel_space_ref_t last_ref;
static bharat_status_t map_result;

static uint32_t new_cap(void) {
    assert(next_cap < CAPS);
    cap_open[next_cap] = true;
    return next_cap++;
}

static void close_cap(uint32_t cap) {
    assert(cap != 0U && cap < CAPS && cap_open[cap]);
    cap_open[cap] = false;
}

static unsigned open_caps(void) {
    unsigned count = 0;
    for (uint32_t i = 0; i < CAPS; ++i) count += cap_open[i];
    return count;
}

int32_t bharat_ipc_recv_envelope_ex(bharat_ipc_endpoint_t endpoint,
                                    bharat_ipc_msg_header_t *header, void *buffer,
                                    uint32_t capacity, uint64_t timeout,
                                    bh_ipc_receive_envelope_v1_t *out) {
    (void)endpoint;
    receive_timeout = timeout;
    if (receive_status != 0) return receive_status;
    assert(capacity >= sizeof(payload) && incoming.payload_size <= sizeof(payload));
    *header = incoming;
    memcpy(buffer, &payload, sizeof(payload));
    *out = envelope;
    return 0;
}

int32_t bharat_ipc_send_ex(bharat_ipc_endpoint_t endpoint,
                           const bharat_ipc_msg_header_t *header, const void *data,
                           uint64_t timeout) {
    assert(endpoint == envelope.reply_send_cap);
    assert(timeout == 0U); /* a client must not be able to hold up the service */
    ++replies;
    reply = *header;
    memcpy(&answer, data, header->payload_size);
    return 0;
}

int32_t bharat_ipc_endpoint_close(bharat_ipc_endpoint_t endpoint) {
    close_cap((uint32_t)endpoint);
    return 0;
}

static bharat_status_t k_create(void *ctx, const bh_vm_create_space_request_v1_t *req,
                                bh_vm_kernel_space_ref_t *out) {
    (void)ctx; (void)req;
    ++kernel_spaces;
    out->space_id = ++last_space;
    return OK;
}
static bharat_status_t k_destroy(void *ctx, bh_vm_kernel_space_ref_t ref) {
    (void)ctx;
    assert(!ref.is_process); /* a program's own space is not the service's to destroy */
    --kernel_spaces;
    return OK;
}
static bharat_status_t k_map(void *ctx, bh_vm_kernel_space_ref_t ref,
                             const bh_vm_map_request_v1_t *req, uint32_t memory_cap) {
    (void)ctx; (void)req;
    assert(cap_open[memory_cap]);
    mapped_with = memory_cap;
    last_ref = ref;
    if (map_result == OK) ++kernel_regions;
    return map_result;
}
static bharat_status_t k_unmap(void *ctx, bh_vm_kernel_space_ref_t ref, uint64_t vaddr,
                               uint64_t length) {
    (void)ctx; (void)vaddr; (void)length;
    last_ref = ref;
    --kernel_regions;
    return OK;
}
static bharat_status_t k_protect(void *ctx, bh_vm_kernel_space_ref_t ref, uint64_t vaddr,
                                 uint64_t length, uint64_t protection, uint64_t type) {
    (void)ctx; (void)ref; (void)vaddr; (void)length; (void)protection; (void)type;
    return OK;
}
static bharat_status_t k_query(void *ctx, bh_vm_kernel_space_ref_t ref, uint64_t vaddr,
                               bh_vm_kernel_query_result_t *out) {
    (void)ctx; (void)ref;
    out->state = BH_VM_REGION_STATE_MAPPED_V1;
    out->vaddr = vaddr;
    return OK;
}
static bool k_client_alive(void *ctx, uint32_t cap, uint64_t process) {
    (void)ctx;
    return cap_open[cap] && !process_dead[cap] && cap_names[cap] == process;
}
static bh_vm_release_t release_result;
static bh_vm_release_t k_release(void *ctx, uint32_t cap) {
    (void)ctx;
    if (release_result != BH_VM_RELEASE_DONE) return release_result;
    close_cap(cap);
    return BH_VM_RELEASE_DONE;
}

/* Sends payload as `process`, with a capability of the given type (0 for none). */
static bharat_status_t request(uint64_t process, uint32_t opcode, uint32_t size,
                               uint32_t authority_type) {
    incoming = (bharat_ipc_msg_header_t){
        .header_version = BHARAT_IPC_HEADER_VERSION_V1, .service_id = VM_MANAGER_SERVICE_ID,
        .interface_version = BH_VM_INTERFACE_VERSION_V1, .opcode = opcode,
        .payload_size = size, .message_id = 77U};
    envelope = (bh_ipc_receive_envelope_v1_t){
        .valid_fields = BH_IPC_ENVELOPE_F_SENDER_PROCESS_OBJECT,
        .sender_process_object_id = process, .reply_send_cap = new_cap(),
        .authority_object_type = authority_type,
        .authority_cap = authority_type != 0U ? new_cap() : 0U};
    if (authority_type == BH_IPC_AUTHORITY_TYPE_PROCESS)
        cap_names[envelope.authority_cap] = lent_process != 0U ? lent_process : process;
    unsigned before = replies;
    memset(&answer, 0xEE, sizeof(answer));
    bharat_status_t status = bh_vm_manager_poll_once(1);
    assert(replies == before + 1U && reply.status == status && reply.message_id == 77U);
    assert(!cap_open[envelope.reply_send_cap]);
    if (status != OK) {
        assert(reply.payload_size == 0U);
        assert(envelope.authority_cap == 0U || !cap_open[envelope.authority_cap]);
    }
    return status;
}

#define PREFIX(type) .abi_version = BH_VM_INTERFACE_VERSION_V1, .struct_size = sizeof(type)

static bharat_status_t create(uint64_t process, uint32_t authority_type) {
    payload.create = (bh_vm_create_space_request_v1_t){
        PREFIX(bh_vm_create_space_request_v1_t), .memory_profile = 1U};
    return request(process, BH_VM_OP_CREATE_SPACE_V1, sizeof(payload.create), authority_type);
}

static bharat_status_t attach(uint64_t process, uint32_t authority_type) {
    payload.attach = (bh_vm_attach_space_request_v1_t){PREFIX(bh_vm_attach_space_request_v1_t)};
    return request(process, BH_VM_OP_ATTACH_SPACE_V1, sizeof(payload.attach), authority_type);
}

static bharat_status_t destroy(uint64_t process, uint64_t space) {
    payload.destroy = (bh_vm_destroy_space_request_v1_t){
        PREFIX(bh_vm_destroy_space_request_v1_t), .vm_space_handle = space};
    return request(process, BH_VM_OP_DESTROY_SPACE_V1, sizeof(payload.destroy), 0U);
}

static bharat_status_t map(uint64_t process, uint64_t space, uint64_t address,
                           uint32_t authority_type) {
    payload.map = (bh_vm_map_request_v1_t){PREFIX(bh_vm_map_request_v1_t),
        .vm_space_handle = space, .vaddr = address, .size = 0x1000U, .protection = 1U};
    return request(process, BH_VM_OP_MAP_V1, sizeof(payload.map), authority_type);
}

static bharat_status_t region_op(uint64_t process, uint32_t opcode, uint64_t space,
                                 uint64_t region) {
    if (opcode == BH_VM_OP_PROTECT_V1) {
        payload.protect = (bh_vm_protect_request_v1_t){PREFIX(bh_vm_protect_request_v1_t),
            .vm_space_handle = space, .region_handle = region, .new_protection = 1U};
        return request(process, opcode, sizeof(payload.protect), 0U);
    }
    payload.unmap = (bh_vm_unmap_request_v1_t){PREFIX(bh_vm_unmap_request_v1_t),
        .vm_space_handle = space, .region_handle = region};
    return request(process, opcode, sizeof(payload.unmap), 0U);
}

static void assert_nothing_left(void) {
    assert(bh_vm_get_active_spaces_count() == 0 && bh_vm_get_active_regions_count() == 0);
    assert(kernel_spaces == 0U && kernel_regions == 0U && open_caps() == 0U);
}

static void test_a_space_belongs_to_its_creator(void) {
    assert(create(ALICE, BH_IPC_AUTHORITY_TYPE_PROCESS) == OK);
    const uint64_t space = answer.create.vm_space_handle;
    assert(map(ALICE, space, 0x10000U, BH_IPC_AUTHORITY_TYPE_MEMORY) == OK);
    assert(mapped_with == envelope.authority_cap && cap_open[mapped_with]);
    const uint64_t region = answer.map.region_handle;

    assert(region_op(BOB, BH_VM_OP_QUERY_V1, space, region) == NOT_FOUND);
    assert(region_op(BOB, BH_VM_OP_PROTECT_V1, space, region) == NOT_FOUND);
    assert(region_op(BOB, BH_VM_OP_UNMAP_V1, space, region) == NOT_FOUND);
    assert(map(BOB, space, 0x20000U, BH_IPC_AUTHORITY_TYPE_MEMORY) == NOT_FOUND);
    assert(destroy(BOB, space) == NOT_FOUND);

    /* Nor through a space of his own */
    assert(create(BOB, BH_IPC_AUTHORITY_TYPE_PROCESS) == OK);
    const uint64_t space_of_bob = answer.create.vm_space_handle;
    assert(region_op(BOB, BH_VM_OP_UNMAP_V1, space_of_bob, region) != OK);
    assert(destroy(BOB, space_of_bob) == OK);

    assert(region_op(ALICE, BH_VM_OP_QUERY_V1, space, region) == OK);
    assert(answer.query.vaddr == 0x10000U);
    assert(region_op(ALICE, BH_VM_OP_PROTECT_V1, space, region) == OK);
    assert(region_op(ALICE, BH_VM_OP_UNMAP_V1, space, region) == OK);
    assert(!cap_open[mapped_with]);
    assert(map(ALICE, space, 0x10000U, BH_IPC_AUTHORITY_TYPE_MEMORY) == OK);
    assert(destroy(ALICE, space) == OK);
    assert(destroy(ALICE, space) == NOT_FOUND);
    assert_nothing_left();
}

static void test_requests_need_their_capability(void) {
    assert(create(ALICE, 0U) == PERM);
    assert(create(ALICE, BH_IPC_AUTHORITY_TYPE_MEMORY) == PERM);
    assert(create(ALICE, BH_IPC_AUTHORITY_TYPE_ENDPOINT) == PERM);
    /* Somebody else's process would keep the space alive after Alice has ended */
    lent_process = BOB;
    assert(create(ALICE, BH_IPC_AUTHORITY_TYPE_PROCESS) == PERM);
    assert(attach(ALICE, BH_IPC_AUTHORITY_TYPE_PROCESS) == PERM);
    lent_process = 0U;
    assert(create(ALICE, BH_IPC_AUTHORITY_TYPE_PROCESS) == OK);
    const uint64_t space = answer.create.vm_space_handle;
    assert(map(ALICE, space, 0x10000U, 0U) == PERM);
    assert(map(ALICE, space, 0x10000U, BH_IPC_AUTHORITY_TYPE_ENDPOINT) == PERM);
    map_result = PERM; /* the kernel does not accept the memory capability */
    assert(map(ALICE, space, 0x10000U, BH_IPC_AUTHORITY_TYPE_MEMORY) == PERM);
    map_result = OK;
    assert(bh_vm_get_active_regions_count() == 0);
    assert(destroy(ALICE, space) == OK);
    assert_nothing_left();
}

static void test_spaces_end_with_their_client(void) {
    assert(create(ALICE, BH_IPC_AUTHORITY_TYPE_PROCESS) == OK);
    const uint32_t process_cap = envelope.authority_cap;
    const uint64_t space = answer.create.vm_space_handle;
    assert(map(ALICE, space, 0x10000U, BH_IPC_AUTHORITY_TYPE_MEMORY) == OK);

    receive_status = BHARAT_IPC_STATUS_ERR_TIMEOUT;
    assert(bh_vm_manager_poll_once(1) == receive_status);
    assert(receive_timeout != UINT64_MAX); /* it wakes up to look after the space */
    assert(bh_vm_get_active_spaces_count() == 1);
    process_dead[process_cap] = true;
    assert(bh_vm_manager_poll_once(1) == receive_status);
    assert_nothing_left();
    assert(bh_vm_manager_poll_once(1) == receive_status);
    assert(receive_timeout == UINT64_MAX); /* and sleeps when there is none */
    receive_status = 0;

    /* Nor does another client's steady traffic keep it */
    assert(create(BOB, BH_IPC_AUTHORITY_TYPE_PROCESS) == OK);
    const uint64_t busy = answer.create.vm_space_handle;
    assert(create(ALICE, BH_IPC_AUTHORITY_TYPE_PROCESS) == OK);
    process_dead[envelope.authority_cap] = true;
    for (unsigned i = 0; i < 32U; ++i)
        assert(region_op(BOB, BH_VM_OP_QUERY_V1, busy, 1U) != OK);
    assert(bh_vm_get_active_spaces_count() == 1);
    assert(destroy(BOB, busy) == OK);
    assert_nothing_left();

    /* Whoever gets the identity of a dead client cannot use its spaces */
    assert(create(ALICE, BH_IPC_AUTHORITY_TYPE_PROCESS) == OK);
    process_dead[envelope.authority_cap] = true;
    assert(destroy(ALICE, answer.create.vm_space_handle) == NOT_FOUND);
    assert_nothing_left();
}

static void test_a_client_cannot_use_up_the_service(void) {
    unsigned spaces = 0;
    while (create(ALICE, BH_IPC_AUTHORITY_TYPE_PROCESS) == OK) ++spaces;
    assert(reply.status == NO_MEMORY && spaces == BH_VM_MAX_SPACES_PER_CLIENT);
    assert(create(BOB, BH_IPC_AUTHORITY_TYPE_PROCESS) == OK);
    const uint64_t space = answer.create.vm_space_handle;
    unsigned regions = 0;
    while (map(BOB, space, 0x10000U + regions * 0x1000U, BH_IPC_AUTHORITY_TYPE_MEMORY) == OK)
        ++regions;
    assert(reply.status == NO_MEMORY && regions == BH_VM_MAX_HELD_CAPS_PER_CLIENT - 2U);
    /* Others still get what is left, until the limit for all is reached */
    uint64_t process = 100U;
    do {
        assert(create(++process, BH_IPC_AUTHORITY_TYPE_PROCESS) == OK);
        const uint64_t other = answer.create.vm_space_handle;
        regions = 0;
        while (regions < 40U &&
               map(process, other, 0x10000U + regions * 0x1000U, BH_IPC_AUTHORITY_TYPE_MEMORY) == OK)
            ++regions;
    } while (regions == 40U);
    assert(reply.status == NO_MEMORY && process > 101U);
    assert(open_caps() == BH_VM_MAX_HELD_CAPS - kernel_spaces);

    for (uint32_t cap = 0; cap < CAPS; ++cap) process_dead[cap] = true;
    bh_vm_manager_sweep();
    assert_nothing_left();
    memset(process_dead, 0, sizeof(process_dead));
}

static void test_an_unconfirmed_release_is_not_forgotten(void) {
    assert(attach(ALICE, BH_IPC_AUTHORITY_TYPE_PROCESS) == OK);
    const uint64_t space = answer.create.vm_space_handle;
    assert(map(ALICE, space, 0x10000U, BH_IPC_AUTHORITY_TYPE_MEMORY) == OK);
    release_result = BH_VM_RELEASE_RETRY;
    bh_vm_manager_sweep();
    assert(bh_vm_get_unreleased_caps_count() == 0U); /* nothing to release yet */
    const bh_vm_destroy_space_request_v1_t end = {PREFIX(bh_vm_destroy_space_request_v1_t),
                                                  .vm_space_handle = space};
    bh_vm_destroy_space_response_v1_t ended;
    assert(bh_vm_handle_destroy_space_v1(&end, &ended) == OK); /* its mappings did end */
    assert(bh_vm_get_unreleased_caps_count() == 2U && open_caps() == 2U);
    bh_vm_manager_sweep();
    assert(bh_vm_get_unreleased_caps_count() == 2U && open_caps() == 2U);

    /* The service wakes up to try again, although it has no space to look after */
    receive_status = BHARAT_IPC_STATUS_ERR_TIMEOUT;
    release_result = BH_VM_RELEASE_DONE;
    assert(bh_vm_manager_poll_once(1) == receive_status && receive_timeout != UINT64_MAX);
    receive_status = 0;
    assert(bh_vm_get_unreleased_caps_count() == 0U);
    assert_nothing_left();
}

static void test_a_failed_release_keeps_its_place(void) {
    assert(attach(ALICE, BH_IPC_AUTHORITY_TYPE_PROCESS) == OK);
    const uint32_t kept = envelope.authority_cap;
    const bh_vm_destroy_space_request_v1_t end = {PREFIX(bh_vm_destroy_space_request_v1_t),
        .vm_space_handle = answer.create.vm_space_handle};
    bh_vm_destroy_space_response_v1_t ended;
    release_result = BH_VM_RELEASE_FAILED;
    assert(bh_vm_handle_destroy_space_v1(&end, &ended) == OK);
    release_result = BH_VM_RELEASE_DONE;
    bh_vm_manager_sweep();
    assert(bh_vm_get_unreleased_caps_count() == 1U && cap_open[kept]);
    /* It counts against the limit of the service */
    unsigned spaces = 0;
    for (uint64_t process = 200U; attach(process, BH_IPC_AUTHORITY_TYPE_PROCESS) == OK; ++process)
        ++spaces;
    assert(spaces <= BH_VM_MAX_HELD_CAPS - 1U);
}

static void test_a_client_lends_its_own_space(void) {
    assert(attach(ALICE, 0U) == PERM);
    assert(attach(ALICE, BH_IPC_AUTHORITY_TYPE_ENDPOINT) == PERM);
    assert(attach(ALICE, BH_IPC_AUTHORITY_TYPE_MEMORY) == PERM);
    assert(attach(ALICE, BH_IPC_AUTHORITY_TYPE_PROCESS) == OK);
    const uint32_t process_cap = envelope.authority_cap;
    const uint64_t space = answer.create.vm_space_handle;
    assert(cap_open[process_cap] && kernel_spaces == 0U);
    assert(map(ALICE, space, 0x10000U, BH_IPC_AUTHORITY_TYPE_MEMORY) == OK);
    const uint64_t region = answer.map.region_handle;
    assert(last_ref.is_process && last_ref.space_id == process_cap);
    assert(map(BOB, space, 0x20000U, BH_IPC_AUTHORITY_TYPE_MEMORY) == NOT_FOUND);
    assert(region_op(BOB, BH_VM_OP_UNMAP_V1, space, region) == NOT_FOUND);
    assert(region_op(ALICE, BH_VM_OP_QUERY_V1, space, region) == OK);
    assert(destroy(ALICE, space) == OK); /* closes process_cap once, or close_cap() asserts */
    assert(last_ref.is_process && !cap_open[process_cap]);
    assert_nothing_left();

    /* A space that vm_manager created is still told apart */
    assert(create(ALICE, BH_IPC_AUTHORITY_TYPE_PROCESS) == OK);
    const uint64_t created = answer.create.vm_space_handle;
    assert(map(ALICE, created, 0x10000U, BH_IPC_AUTHORITY_TYPE_MEMORY) == OK);
    assert(!last_ref.is_process);
    assert(destroy(ALICE, created) == OK);

    assert(attach(ALICE, BH_IPC_AUTHORITY_TYPE_PROCESS) == OK);
    process_dead[envelope.authority_cap] = true;
    assert(map(ALICE, answer.create.vm_space_handle, 0x10000U,
               BH_IPC_AUTHORITY_TYPE_MEMORY) == NOT_FOUND);
    assert_nothing_left();

    unsigned spaces = 0;
    while (attach(ALICE, BH_IPC_AUTHORITY_TYPE_PROCESS) == OK) ++spaces;
    assert(spaces == BH_VM_MAX_SPACES_PER_CLIENT);
    for (uint32_t cap = 0; cap < CAPS; ++cap) process_dead[cap] = true;
    bh_vm_manager_sweep();
    memset(process_dead, 0, sizeof(process_dead));
    assert_nothing_left();
}

static void test_malformed_requests_change_nothing(void) {
    const uint32_t size = sizeof(payload.create);
    assert(request(0U, BH_VM_OP_CREATE_SPACE_V1, size, BH_IPC_AUTHORITY_TYPE_PROCESS) == PERM);
    assert(request(ALICE, BH_VM_OP_CREATE_SPACE_V1, size + 1U,
                   BH_IPC_AUTHORITY_TYPE_ENDPOINT) == BHARAT_IPC_STATUS_ERR_LENGTH);
    assert(request(ALICE, 0xFFU, 0U, 0U) == BHARAT_IPC_STATUS_ERR_OPCODE);

    envelope = (bh_ipc_receive_envelope_v1_t){
        .valid_fields = BH_IPC_ENVELOPE_F_SENDER_PROCESS_OBJECT, .sender_process_object_id = ALICE};
    incoming.opcode = BH_VM_OP_CREATE_SPACE_V1;
    incoming.payload_size = size;
    const bharat_ipc_msg_header_t good = incoming;
    const unsigned before = replies;

    /* Integers on the wire are claims, not capabilities */
    for (unsigned guess = 1; guess < 1000; ++guess) {
        incoming.capability_transfer = guess;
        incoming.reply_endpoint = guess;
        assert(bh_vm_manager_poll_once(1) == PERM);
    }
    incoming = good;
    incoming.interface_version = 2;
    assert(bh_vm_manager_poll_once(1) == BHARAT_IPC_STATUS_ERR_VERSION);
    incoming.interface_version = 0; /* names spaces by number */
    incoming.opcode = VM_OP_MAP;
    incoming.payload_size = sizeof(vm_req_map_t);
    assert(bh_vm_manager_poll_once(1) == PERM);
    incoming = good;
    incoming.flags = BHARAT_IPC_FLAG_CAP_TRANSFER;
    assert(bh_vm_manager_poll_once(1) == BHARAT_IPC_STATUS_ERR_INVALID);
    incoming = good;
    incoming.service_id = 0;
    assert(bh_vm_manager_poll_once(1) == BHARAT_IPC_STATUS_ERR_INVALID);
    assert(replies == before); /* nobody gave it a reply capability */
    assert_nothing_left();
}

int main(void) {
    const bh_vm_authority_ops_t kernel = {.space_create = k_create, .space_destroy = k_destroy,
        .map = k_map, .unmap = k_unmap, .protect = k_protect, .query = k_query,
        .client_alive = k_client_alive, .release_cap = k_release};
    vm_manager_init();
    assert(bh_vm_set_authority_ops(&kernel) == OK);
    test_a_space_belongs_to_its_creator();
    test_requests_need_their_capability();
    test_spaces_end_with_their_client();
    test_a_client_cannot_use_up_the_service();
    test_a_client_lends_its_own_space();
    test_malformed_requests_change_nothing();
    test_an_unconfirmed_release_is_not_forgotten();
    test_a_failed_release_keeps_its_place(); /* last: it leaves that capability behind */
    puts("vm_manager serves only its own clients: OK");
    return 0;
}
