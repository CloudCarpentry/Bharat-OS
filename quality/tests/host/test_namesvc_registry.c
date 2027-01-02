/* The name service lets only the start of a service that registered a name remove it, keeps the
 * capability to the endpoint, and asks the kernel about it whenever the name is used (ADR-056). */
#include <stdio.h>
#include <string.h>

#include <bharat/uapi/ipc/status.h>
#include <ipc_dispatch.h>
#include <registry.h>

#include "mock_same_object.h"

#define SEND BH_CAP_RIGHT_ENDPOINT_SEND
#define RECEIVE BH_CAP_RIGHT_ENDPOINT_RECEIVE
#define FIRST 501U /* starts of services */
#define SECOND 502U

long bh_syscall(long nr, long a1, long a2, long a3, long a4, long a5, long a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    assert(nr == SYSCALL_CAPABILITY_INVOKE);
    return mock_invoke((const void *)(uintptr_t)a1);
}

static void restart(void) {
    memset(g_mock_caps, 0, sizeof(g_mock_caps));
    g_mock_closed = 0U;
    namesvc_registry_init();
}

static uint64_t find(const char *name, uint32_t version, bool exact) {
    bharat_cap_handle_t endpoint = 0;
    const int32_t status = namesvc_registry_lookup(name, version, exact, &endpoint, NULL, NULL, NULL);
    assert((status == NAMESVC_STATUS_OK) == (endpoint != 0));
    return endpoint;
}

static void test_names_and_versions(void) {
    restart();
    assert(find("a", 0, false) == 0);
    assert(namesvc_registry_add("a", 7, 1, 0, mock_cap(10, 1, SEND), FIRST) == NAMESVC_STATUS_OK);
    assert(namesvc_registry_add("a", 7, 2, 0, mock_cap(11, 1, SEND), FIRST) == NAMESVC_STATUS_OK);
    assert(namesvc_registry_add("b", 8, 1, 0, mock_cap(12, 2, SEND), SECOND) == NAMESVC_STATUS_OK);
    assert(find("a", 1, true) == 10 && find("a", 1, false) == 11 && find("b", 0, false) == 12);
    assert(find("a", 3, false) == 0 && find("a", 3, true) == 0);
    /* A newer version would be what everybody finds, so only the owner of the name may add one */
    assert(namesvc_registry_add("a", 7, 3, 0, mock_cap(14, 2, SEND), SECOND) == NAMESVC_STATUS_ERR_EXISTS);
    assert(find("a", 0, false) == 11);

    char name[NAMESVC_MAX_NAME_LEN + 1U];
    memset(name, 'x', sizeof(name));
    name[NAMESVC_MAX_NAME_LEN] = '\0';
    mock_cap(13, 3, SEND);
    assert(namesvc_registry_add(name, 0, 1, 0, 13, FIRST) == NAMESVC_STATUS_ERR_INVAL);
    assert(namesvc_registry_add("", 0, 1, 0, 13, FIRST) == NAMESVC_STATUS_ERR_INVAL);
    assert(namesvc_registry_add("c", 0, 1, 0, 0, FIRST) == NAMESVC_STATUS_ERR_INVAL);
}

static void test_who_may_register(void) {
    restart();
    /* A program that is no service */
    assert(namesvc_registry_add("a", 0, 1, 0, mock_cap(10, 1, SEND), 0) == NAMESVC_STATUS_ERR_PERM);
    /* A number that names nothing, and a capability that nobody could send to */
    assert(namesvc_registry_add("a", 0, 1, 0, 99, FIRST) == NAMESVC_STATUS_ERR_PERM);
    assert(namesvc_registry_add("a", 0, 1, 0, mock_cap(11, 1, RECEIVE), FIRST) == NAMESVC_STATUS_ERR_PERM);
    /* A number that no handle can be */
    assert(namesvc_registry_add("a", 0, 1, 0, (1ULL << 32) | 10U, FIRST) == NAMESVC_STATUS_ERR_PERM);
    assert(find("a", 0, false) == 0);
}

static void test_who_may_remove(void) {
    restart();
    assert(namesvc_registry_add("a", 0, 1, 0, mock_cap(10, 1, SEND), FIRST) == NAMESVC_STATUS_OK);
    /* Any client can look the name up, and then has a capability to the endpoint */
    const uint32_t of_client = mock_cap(20, 1, SEND);
    assert(namesvc_registry_remove("a", of_client, SECOND) == NAMESVC_STATUS_ERR_NOTFOUND);
    assert(namesvc_registry_remove("a", of_client, 0) == NAMESVC_STATUS_ERR_PERM);
    /* The right service with a capability to something else, or with none */
    assert(namesvc_registry_remove("a", mock_cap(21, 2, SEND), FIRST) == NAMESVC_STATUS_ERR_NOTFOUND);
    assert(namesvc_registry_remove("a", 0, FIRST) == NAMESVC_STATUS_ERR_NOTFOUND);
    assert(find("a", 0, false) == 10);

    assert(namesvc_registry_remove("a", mock_cap(22, 1, SEND), FIRST) == NAMESVC_STATUS_OK);
    assert(find("a", 0, false) == 0 && g_mock_caps[10].object == 0U && g_mock_closed == 1U);
}

static void test_service_starts_again(void) {
    restart();
    assert(namesvc_registry_add("a", 0, 1, 0, mock_cap(10, 1, SEND), FIRST) == NAMESVC_STATUS_OK);
    mock_cap(11, 2, SEND);
    /* Nobody takes the name as long as the service runs */
    assert(namesvc_registry_add("a", 0, 1, 0, 11, SECOND) == NAMESVC_STATUS_ERR_EXISTS);
    mock_end_object(1);
    /* Nobody gets the dead endpoint, and the next start of the service gets the name */
    assert(find("a", 0, false) == 0);
    assert(namesvc_registry_add("a", 0, 1, 0, 11, SECOND) == NAMESVC_STATUS_OK);
    assert(find("a", 0, false) == 11);
    /* The start before cannot remove it, not even with a capability to the new endpoint */
    assert(namesvc_registry_remove("a", mock_cap(12, 2, SEND), FIRST) == NAMESVC_STATUS_ERR_NOTFOUND);
    assert(find("a", 0, false) == 11);
}

static void test_revoked_while_registered(void) {
    restart();
    assert(namesvc_registry_add("a", 0, 1, 0, mock_cap(10, 1, SEND), FIRST) == NAMESVC_STATUS_OK);
    assert(namesvc_registry_add("a", 0, 2, 0, mock_cap(11, 1, SEND), FIRST) == NAMESVC_STATUS_OK);
    assert(find("a", 0, false) == 11);
    mock_revoke(11); /* the answer before must not be remembered */
    assert(find("a", 0, false) == 10);
    /* The number comes back for something else. The record is gone and does not mean that. */
    mock_cap(11, 5, SEND);
    assert(find("a", 0, false) == 10 && find("a", 2, true) == 0);
}

static void test_full_registry(void) {
    char name[16];
    restart();
    for (uint32_t i = 0; i < NAMESVC_MAX_ENTRIES; ++i) {
        (void)snprintf(name, sizeof(name), "svc%u", i);
        assert(namesvc_registry_add(name, 0, 0, 0, mock_cap(i + 1U, i + 1U, SEND), FIRST) ==
               NAMESVC_STATUS_OK);
    }
    mock_cap(500, 500, SEND);
    assert(namesvc_registry_add("more", 0, 0, 0, 500, FIRST) == NAMESVC_STATUS_ERR_NOSPACE);
    mock_end_object(200); /* nobody looks for this name again */
    assert(namesvc_registry_add("more", 0, 0, 0, 500, FIRST) == NAMESVC_STATUS_OK);
    assert(find("more", 0, false) == 500 && find("svc199", 0, false) == 0 && find("svc198", 0, false) == 199);
}

/* The same through the messages, where the sender can claim anything */
static int32_t ask(uint32_t opcode, const char *name, uint32_t cap, const bh_ipc_receive_envelope_v1_t *env) {
    bharat_ipc_contract_header_t header = {.opcode = opcode, .payload_size = sizeof(namesvc_ipc_req_t),
                                           .capability_transfer = cap};
    namesvc_ipc_req_t request = {.opcode = opcode};
    namesvc_ipc_res_t answer = {0};
    strncpy(request.u.reg.service_name, name, NAMESVC_MAX_NAME_LEN - 1U);
    namesvc_ipc_handle_request(&header, &request, &answer, namesvc_registrant(env));
    return answer.status;
}

static void test_sender_is_from_the_kernel(void) {
    restart();
    mock_cap(10, 1, SEND);
    bh_ipc_receive_envelope_v1_t env = {.sender_process_object_id = FIRST, .service_incarnation_id = FIRST,
        .sender_pid = FIRST};
    /* Values that the kernel does not vouch for */
    assert(ask(BHARAT_NAMESVC_OP_REGISTER, "a", 10, &env) == BHARAT_IPC_STATUS_ERR_PERM);
    env.valid_fields = BH_IPC_ENVELOPE_F_SENDER_PID | BH_IPC_ENVELOPE_F_SENDER_PROCESS_OBJECT;
    assert(ask(BHARAT_NAMESVC_OP_REGISTER, "a", 10, &env) == BHARAT_IPC_STATUS_ERR_PERM);
    env.valid_fields |= BH_IPC_ENVELOPE_F_SERVICE_INCARNATION;
    assert(ask(BHARAT_NAMESVC_OP_REGISTER, "a", 10, &env) == BHARAT_IPC_STATUS_OK);

    env.sender_process_object_id = env.service_incarnation_id = SECOND;
    assert(ask(BHARAT_NAMESVC_OP_UNREGISTER, "a", mock_cap(20, 1, SEND), &env) != BHARAT_IPC_STATUS_OK);
    assert(ask(BHARAT_NAMESVC_OP_LOOKUP, "a", 0, &(bh_ipc_receive_envelope_v1_t){0}) == BHARAT_IPC_STATUS_OK);
}

int main(void) {
    test_names_and_versions();
    test_who_may_register();
    test_who_may_remove();
    test_service_starts_again();
    test_revoked_while_registered();
    test_full_registry();
    test_sender_is_from_the_kernel();
    puts("namesvc registry tests passed");
    return 0;
}
