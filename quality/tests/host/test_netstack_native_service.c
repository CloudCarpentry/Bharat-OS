#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "checksum.h"
#include "ipv4.h"
#include "loopback.h"
#include "netbuf.h"
#include "netstack_auth.h"
#include "netstack_ipc.h"
#include "netstack_runtime.h"
#include "netstack_transfer.h"
#include "netstack_transport.h"
#include "socket_table.h"
#include "tcp.h"

#include <bharat/cap/cap_validate.h>
#include <bharat/uapi/capability/rights.h>
#include <bharat/uapi/init/bootstrap.h>
#include <bharat/uapi/ipc/contract.h>
#include <bharat/uapi/ipc/envelope.h>
#include <bharat/uapi/services/service_ids.h>

/* Host stubs for non-loopback network paths. */
int arp_resolve(uint32_t ip, uint8_t *mac) { (void)ip; (void)mac; return -1; }
int ethernet_tx(netbuf_t *nb, const uint8_t *dst_mac, uint16_t proto) {
    (void)nb; (void)dst_mac; (void)proto; return -1;
}

static const uint32_t LOCAL_IP = IPV4_ADDR(10, 0, 2, 15);
static const uint32_t PEER_IP  = IPV4_ADDR(10, 0, 2, 16);
static const uint32_t LOOP_IP  = IPV4_ADDR(127, 0, 0, 1);

/* Distinct full 64-bit identities with the same low 32 bits, to catch any
 * accidental truncation to uint32_t. */
static const uint64_t ALICE_ID = 0x00000001AABBCCDDULL;
static const uint64_t BOB_ID   = 0x00000002AABBCCDDULL;
static const uint64_t EVE_ID   = 0x00000003AABBCCDDULL;

#define ALICE_SERVICE_CAP 0x101u
#define BOB_SERVICE_CAP   0x102u
#define EVE_SERVICE_CAP   0x103u
#define SPOOF_SERVICE_CAP 0x104u
#define NOSEND_CAP        0x105u
#define WRONGSCOPE_CAP    0x106u
#define ALICE_REPLY_CAP   0x201u
#define BOB_REPLY_CAP     0x202u
#define BAD_REPLY_CAP     0x1FFu

static const netstack_service_identity_t TEST_ID = {
    .boot_session_id = 0x1111222233334444ULL,
    .service_incarnation_id = 0x5555666677778888ULL,
    .service_id = BHARAT_SERVICE_NETSTACK,
};

/* ---- Mock capability validation backend ---- */
typedef struct {
    uint32_t handle;
    bharat_cap_object_type_t type;
    uint64_t object_id;
    uint64_t rights;
    bharat_cap_scope_t scope;
    uint64_t owner;
    int active;
} mock_cap_t;

#define MOCK_CAP_MAX 32
static mock_cap_t g_caps[MOCK_CAP_MAX];
static int g_cap_count;

static void add_cap(uint32_t handle, bharat_cap_object_type_t type, uint64_t object_id,
                    uint64_t rights, bharat_cap_scope_kind_t scope_kind, uint64_t scope_id,
                    uint64_t owner) {
    assert(g_cap_count < MOCK_CAP_MAX);
    mock_cap_t *c = &g_caps[g_cap_count++];
    c->handle = handle;
    c->type = type;
    c->object_id = object_id;
    c->rights = rights;
    c->scope.kind = scope_kind;
    c->scope.scope_id = scope_id;
    c->owner = owner;
    c->active = 1;
}

static void mock_caps_init(void) {
    g_cap_count = 0;
    add_cap(ALICE_SERVICE_CAP, BHARAT_CAP_OBJ_SERVICE, BHARAT_SERVICE_NETSTACK,
            NETSTACK_CAP_RIGHT_ALL, BHARAT_CAP_SCOPE_SERVICE, BHARAT_SERVICE_NETSTACK, ALICE_ID);
    add_cap(BOB_SERVICE_CAP, BHARAT_CAP_OBJ_SERVICE, BHARAT_SERVICE_NETSTACK,
            NETSTACK_CAP_RIGHT_ALL, BHARAT_CAP_SCOPE_SERVICE, BHARAT_SERVICE_NETSTACK, BOB_ID);
    add_cap(EVE_SERVICE_CAP, BHARAT_CAP_OBJ_SERVICE, BHARAT_SERVICE_NETSTACK,
            NETSTACK_CAP_RIGHT_ALL & ~NETSTACK_CAP_RIGHT_CREATE,
            BHARAT_CAP_SCOPE_SERVICE, BHARAT_SERVICE_NETSTACK, EVE_ID);
    add_cap(SPOOF_SERVICE_CAP, BHARAT_CAP_OBJ_SERVICE, BHARAT_SERVICE_NETSTACK,
            NETSTACK_CAP_RIGHT_ALL, BHARAT_CAP_SCOPE_SERVICE, BHARAT_SERVICE_NETSTACK, BOB_ID);
    add_cap(NOSEND_CAP, BHARAT_CAP_OBJ_SERVICE, BHARAT_SERVICE_NETSTACK,
            NETSTACK_CAP_RIGHT_ALL & ~NETSTACK_CAP_RIGHT_SEND,
            BHARAT_CAP_SCOPE_SERVICE, BHARAT_SERVICE_NETSTACK, ALICE_ID);
    add_cap(WRONGSCOPE_CAP, BHARAT_CAP_OBJ_SERVICE, BHARAT_SERVICE_NETSTACK,
            NETSTACK_CAP_RIGHT_ALL, BHARAT_CAP_SCOPE_GLOBAL, 0ULL, ALICE_ID);
    add_cap(ALICE_REPLY_CAP, BHARAT_CAP_OBJ_ENDPOINT, 0ULL, BH_CAP_RIGHT_ENDPOINT_SEND,
            BHARAT_CAP_SCOPE_GLOBAL, 0ULL, ALICE_ID);
    add_cap(BOB_REPLY_CAP, BHARAT_CAP_OBJ_ENDPOINT, 0ULL, BH_CAP_RIGHT_ENDPOINT_SEND,
            BHARAT_CAP_SCOPE_GLOBAL, 0ULL, BOB_ID);
    add_cap(BAD_REPLY_CAP, BHARAT_CAP_OBJ_ENDPOINT, 0ULL, 0ULL,
            BHARAT_CAP_SCOPE_GLOBAL, 0ULL, ALICE_ID);
    /* Extra reply endpoints for repeated requests. */
    for (uint32_t i = 0; i < 8; i++) {
        add_cap(0x210u + i, BHARAT_CAP_OBJ_ENDPOINT, 0ULL, BH_CAP_RIGHT_ENDPOINT_SEND,
                BHARAT_CAP_SCOPE_GLOBAL, 0ULL, 0ULL);
    }
}

static bharat_cap_status_t mock_cap_validate(
    bharat_cap_handle_t handle,
    bharat_cap_object_type_t expected_object_type,
    uint64_t expected_object_id,
    uint64_t required_rights,
    const bharat_cap_scope_t *required_scope,
    bharat_cap_validation_result_t *out_result) {
    if (!out_result) {
        return BHARAT_CAP_INVALID;
    }
    memset(out_result, 0, sizeof(*out_result));
    out_result->allowed = false;
    out_result->status = BHARAT_CAP_INVALID;
    mock_cap_t *found = NULL;
    for (int i = 0; i < g_cap_count; i++) {
        if (g_caps[i].handle == (uint32_t)handle) {
            found = &g_caps[i];
            break;
        }
    }
    if (!found || !found->active) {
        return BHARAT_CAP_INVALID;
    }
    out_result->descriptor.handle = handle;
    out_result->descriptor.object_type = found->type;
    out_result->descriptor.object_id = found->object_id;
    out_result->descriptor.rights = found->rights;
    out_result->descriptor.scope = found->scope;
    out_result->descriptor.owner_principal_id = found->owner;
    out_result->descriptor.state = 1;

    if (found->type != expected_object_type) {
        out_result->status = BHARAT_CAP_OBJECT_MISMATCH;
        return BHARAT_CAP_OBJECT_MISMATCH;
    }
    if (expected_object_id != 0ULL && found->object_id != expected_object_id) {
        out_result->status = BHARAT_CAP_OBJECT_MISMATCH;
        return BHARAT_CAP_OBJECT_MISMATCH;
    }
    if ((found->rights & required_rights) != required_rights) {
        out_result->status = BHARAT_CAP_RIGHTS_DENIED;
        return BHARAT_CAP_RIGHTS_DENIED;
    }
    if (required_scope && required_scope->kind != BHARAT_CAP_SCOPE_GLOBAL) {
        if (found->scope.kind != required_scope->kind ||
            found->scope.scope_id != required_scope->scope_id) {
            out_result->status = BHARAT_CAP_SCOPE_DENIED;
            return BHARAT_CAP_SCOPE_DENIED;
        }
    }
    out_result->allowed = true;
    out_result->status = BHARAT_CAP_OK;
    return BHARAT_CAP_OK;
}

/* ---- Mock transfer memory capability table ---- */
typedef struct {
    uint32_t cap;
    uint64_t owner;
    int active;
    int revoked;
} mem_cap_t;
#define MEM_CAP_MAX 16
static mem_cap_t g_mem_caps[MEM_CAP_MAX];
static int g_mem_count;

static void add_mem_cap(uint32_t cap, uint64_t owner) {
    assert(g_mem_count < MEM_CAP_MAX);
    g_mem_caps[g_mem_count++] = (mem_cap_t){.cap = cap, .owner = owner, .active = 1, .revoked = 0};
}
static void revoke_mem_cap(uint32_t cap) {
    for (int i = 0; i < g_mem_count; i++) {
        if (g_mem_caps[i].cap == cap) {
            g_mem_caps[i].revoked = 1;
            return;
        }
    }
    assert(0);
}
static int32_t transfer_cap_check(void *ctx, uint32_t cap, uint64_t owner, uint32_t rights) {
    (void)ctx;
    (void)rights;
    for (int i = 0; i < g_mem_count; i++) {
        if (g_mem_caps[i].cap == cap) {
            if (!g_mem_caps[i].active || g_mem_caps[i].revoked) return NETSTACK_IPC_ERR_DENIED;
            if (g_mem_caps[i].owner != owner) return NETSTACK_IPC_ERR_DENIED;
            return NETSTACK_IPC_OK;
        }
    }
    return NETSTACK_IPC_ERR_DENIED;
}

/* ---- Clock and test state ---- */
static uint64_t g_now_ms = 1000ULL;
static uint64_t test_clock_ms(void *ctx) { (void)ctx; return g_now_ms; }

static netstack_native_service_t g_svc;
static netstack_runtime_t g_rt;
static uint32_t g_next_reply_cap = 0x210u;

static void setup(void) {
    bharat_cap_set_validate_backend_for_tests(mock_cap_validate);
    mock_caps_init();
    g_mem_count = 0;
    g_next_reply_cap = 0x210u;
    g_now_ms = 1000ULL;
    tcp_set_clock(test_clock_ms, NULL);
    tcp_set_isn_seed(0x12340000u);
    tcp_set_output_hook(NULL, NULL);
    ipv4_set_local_ip(LOCAL_IP);

    netstack_transfer_cap_check_t tcheck = {.ctx = NULL, .check = transfer_cap_check};
    netstack_transfer_init(&tcheck);

    netstack_runtime_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.identity = TEST_ID;
    cfg.deferred_loopback = true;
    cfg.external_backend.poll = NULL;
    cfg.external_backend.ctx = NULL;
    assert(netstack_runtime_init(&g_rt, &cfg) == 0);
    netstack_native_init(&g_svc, &TEST_ID);
}

static uint32_t next_reply(void) {
    uint32_t cap = g_next_reply_cap++;
    if (cap > 0x217u) {
        cap = 0x210u;
    }
    return cap;
}

static bh_ipc_receive_envelope_v1_t make_env(uint64_t sender, uint32_t service_cap,
                                             uint32_t reply_cap) {
    bh_ipc_receive_envelope_v1_t env;
    memset(&env, 0, sizeof(env));
    env.version = BH_IPC_RECEIVE_ENVELOPE_VERSION_V1;
    env.struct_size = (uint32_t)sizeof(env);
    env.valid_fields = BH_IPC_ENVELOPE_F_SENDER_PID |
                       BH_IPC_ENVELOPE_F_SENDER_PROCESS_OBJECT |
                       BH_IPC_ENVELOPE_F_BOOT_SESSION |
                       BH_IPC_ENVELOPE_F_SERVICE_INCARNATION |
                       BH_IPC_ENVELOPE_F_AUTHORITY_CAP |
                       BH_IPC_ENVELOPE_F_REPLY_SEND_CAP |
                       BH_IPC_ENVELOPE_F_MESSAGE_ID |
                       BH_IPC_ENVELOPE_F_DELIVERY_GENERATION;
    env.sender_pid = sender;
    env.sender_process_object_id = sender;
    env.boot_session_id = TEST_ID.boot_session_id;
    env.service_incarnation_id = TEST_ID.service_incarnation_id;
    env.authority_cap = service_cap;
    env.authority_object_type = BH_IPC_AUTHORITY_TYPE_ENDPOINT;
    env.authority_rights = NETSTACK_CAP_RIGHT_ALL;
    env.reply_send_cap = reply_cap;
    env.message_id = 1ULL;
    env.delivery_generation = 1ULL;
    return env;
}

static bharat_ipc_contract_header_t make_hdr(uint32_t opcode) {
    bharat_ipc_contract_header_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.header_version = BHARAT_IPC_HEADER_VERSION_V1;
    hdr.service_id = BHARAT_SERVICE_NETSTACK;
    hdr.interface_version = NETSTACK_COMPACT_ABI_DRAFT;
    hdr.opcode = opcode;
    hdr.payload_size = (uint32_t)sizeof(netstack_compact_req_t);
    return hdr;
}

static int32_t call_req(const bh_ipc_receive_envelope_v1_t *env, uint32_t opcode,
                        const netstack_compact_req_t *req, netstack_compact_resp_t *out) {
    bharat_ipc_contract_header_t hdr = make_hdr(opcode);
    netstack_compact_resp_t resp;
    int32_t st = netstack_native_dispatch(&g_svc, env, &hdr, req, &resp);
    if (out) *out = resp;
    return st;
}

static int32_t op_client(uint64_t sender, uint32_t service_cap, uint32_t opcode,
                         const netstack_compact_req_t *req, netstack_compact_resp_t *out) {
    bh_ipc_receive_envelope_v1_t env = make_env(sender, service_cap, next_reply());
    return call_req(&env, opcode, req, out);
}

static void clear_req(netstack_compact_req_t *r) { memset(r, 0, sizeof(*r)); }

static int32_t op_create(uint64_t who, uint32_t cap, uint32_t proto,
                         netstack_compact_resp_t *out) {
    netstack_compact_req_t r;
    clear_req(&r);
    r.flags = (uint16_t)proto;
    return op_client(who, cap, NETSTACK_OP_SOCKET_CREATE, &r, out);
}
static int32_t op_bind(uint64_t who, uint32_t cap, int32_t sid, uint32_t gen,
                       uint32_t addr, uint16_t port) {
    netstack_compact_req_t r;
    netstack_compact_resp_t out;
    clear_req(&r);
    r.sock_id = (uint16_t)sid;
    r.generation = gen;
    r.addr = addr;
    r.port = port;
    return op_client(who, cap, NETSTACK_OP_SOCKET_BIND, &r, &out);
}
static int32_t op_listen(uint64_t who, uint32_t cap, int32_t sid, uint32_t gen,
                         uint16_t backlog) {
    netstack_compact_req_t r;
    netstack_compact_resp_t out;
    clear_req(&r);
    r.sock_id = (uint16_t)sid;
    r.generation = gen;
    r.flags = backlog;
    return op_client(who, cap, NETSTACK_OP_SOCKET_LISTEN, &r, &out);
}
static int32_t op_accept(uint64_t who, uint32_t cap, int32_t sid, uint32_t gen,
                         netstack_compact_resp_t *out) {
    netstack_compact_req_t r;
    clear_req(&r);
    r.sock_id = (uint16_t)sid;
    r.generation = gen;
    return op_client(who, cap, NETSTACK_OP_SOCKET_ACCEPT, &r, out);
}
static int32_t op_connect(uint64_t who, uint32_t cap, int32_t sid, uint32_t gen,
                          uint32_t addr, uint16_t port, netstack_compact_resp_t *out) {
    netstack_compact_req_t r;
    clear_req(&r);
    r.sock_id = (uint16_t)sid;
    r.generation = gen;
    r.addr = addr;
    r.port = port;
    return op_client(who, cap, NETSTACK_OP_SOCKET_CONNECT, &r, out);
}
static int32_t op_register(uint64_t who, uint32_t cap, uint32_t mem_cap,
                           uint16_t size, uint16_t rights, netstack_compact_resp_t *out) {
    netstack_compact_req_t r;
    clear_req(&r);
    r.buffer_cap = mem_cap;
    r.data_len = size;
    r.flags = rights;
    return op_client(who, cap, NETSTACK_OP_BUFFER_REGISTER, &r, out);
}
static int32_t op_release(uint64_t who, uint32_t cap, uint32_t token) {
    netstack_compact_req_t r;
    netstack_compact_resp_t out;
    clear_req(&r);
    r.transfer_id = token;
    return op_client(who, cap, NETSTACK_OP_BUFFER_RELEASE, &r, &out);
}
static int32_t op_send(uint64_t who, uint32_t cap, int32_t sid, uint32_t gen,
                       uint32_t addr, uint16_t port, uint32_t token,
                       uint16_t offset, uint16_t len, netstack_compact_resp_t *out) {
    netstack_compact_req_t r;
    clear_req(&r);
    r.sock_id = (uint16_t)sid;
    r.generation = gen;
    r.addr = addr;
    r.port = port;
    r.transfer_id = token;
    r.offset = offset;
    r.data_len = len;
    return op_client(who, cap, NETSTACK_OP_SOCKET_SEND, &r, out);
}
static int32_t op_recv(uint64_t who, uint32_t cap, int32_t sid, uint32_t gen,
                       uint32_t token, uint16_t offset, uint16_t max_len,
                       netstack_compact_resp_t *out) {
    netstack_compact_req_t r;
    clear_req(&r);
    r.sock_id = (uint16_t)sid;
    r.generation = gen;
    r.transfer_id = token;
    r.offset = offset;
    r.data_len = max_len;
    return op_client(who, cap, NETSTACK_OP_SOCKET_RECV, &r, out);
}
static int32_t op_close(uint64_t who, uint32_t cap, int32_t sid, uint32_t gen) {
    netstack_compact_req_t r;
    netstack_compact_resp_t out;
    clear_req(&r);
    r.sock_id = (uint16_t)sid;
    r.generation = gen;
    return op_client(who, cap, NETSTACK_OP_SOCKET_CLOSE, &r, &out);
}

static void fill_pattern(uint8_t *buf, uint16_t len, uint8_t tag) {
    for (uint16_t i = 0; i < len; i++) {
        buf[i] = (uint8_t)(tag * 29u + i * 7u + (i >> 2));
    }
}

/* ---- Tests ---- */

static void test_envelope_validation(void) {
    setup();
    netstack_compact_req_t r;
    clear_req(&r);
    r.flags = NETSTACK_PROTO_TCP;
    netstack_compact_resp_t out;
    bharat_ipc_contract_header_t hdr = make_hdr(NETSTACK_OP_SOCKET_CREATE);

    /* Null environment objects fail closed. */
    assert(netstack_native_dispatch(&g_svc, NULL, &hdr, &r, &out) == NETSTACK_IPC_ERR_INVALID);
    assert(netstack_native_dispatch(NULL, &(bh_ipc_receive_envelope_v1_t){0}, &hdr, &r, &out) == NETSTACK_IPC_ERR_INVALID);

    /* Missing/malformed envelopes. */
    bh_ipc_receive_envelope_v1_t env = make_env(ALICE_ID, ALICE_SERVICE_CAP, ALICE_REPLY_CAP);
    env.version = 2u;
    assert(call_req(&env, NETSTACK_OP_SOCKET_CREATE, &r, &out) == NETSTACK_IPC_ERR_DENIED);

    env = make_env(ALICE_ID, ALICE_SERVICE_CAP, ALICE_REPLY_CAP);
    env.struct_size = 12u;
    assert(call_req(&env, NETSTACK_OP_SOCKET_CREATE, &r, &out) == NETSTACK_IPC_ERR_DENIED);

    env = make_env(ALICE_ID, ALICE_SERVICE_CAP, ALICE_REPLY_CAP);
    env.valid_fields &= ~BH_IPC_ENVELOPE_F_SENDER_PROCESS_OBJECT;
    assert(call_req(&env, NETSTACK_OP_SOCKET_CREATE, &r, &out) == NETSTACK_IPC_ERR_DENIED);

    env = make_env(ALICE_ID, ALICE_SERVICE_CAP, ALICE_REPLY_CAP);
    env.valid_fields &= ~BH_IPC_ENVELOPE_F_AUTHORITY_CAP;
    assert(call_req(&env, NETSTACK_OP_SOCKET_CREATE, &r, &out) == NETSTACK_IPC_ERR_DENIED);

    env = make_env(0ULL, ALICE_SERVICE_CAP, ALICE_REPLY_CAP);
    assert(call_req(&env, NETSTACK_OP_SOCKET_CREATE, &r, &out) == NETSTACK_IPC_ERR_DENIED);

    env = make_env(ALICE_ID, 0u, ALICE_REPLY_CAP);
    assert(call_req(&env, NETSTACK_OP_SOCKET_CREATE, &r, &out) == NETSTACK_IPC_ERR_DENIED);

    env = make_env(ALICE_ID, ALICE_SERVICE_CAP, ALICE_REPLY_CAP);
    env.boot_session_id ^= 1ULL;
    assert(call_req(&env, NETSTACK_OP_SOCKET_CREATE, &r, &out) == NETSTACK_IPC_ERR_DENIED);

    env = make_env(ALICE_ID, ALICE_SERVICE_CAP, ALICE_REPLY_CAP);
    env.service_incarnation_id ^= 1ULL;
    assert(call_req(&env, NETSTACK_OP_SOCKET_CREATE, &r, &out) == NETSTACK_IPC_ERR_DENIED);

    env = make_env(ALICE_ID, ALICE_SERVICE_CAP, ALICE_REPLY_CAP);
    env.authority_object_type = BH_IPC_AUTHORITY_TYPE_MEMORY;
    assert(call_req(&env, NETSTACK_OP_SOCKET_CREATE, &r, &out) == NETSTACK_IPC_ERR_DENIED);

    /* Owner/principal spoof: cap belongs to Bob, envelope claims Alice. */
    env = make_env(ALICE_ID, SPOOF_SERVICE_CAP, ALICE_REPLY_CAP);
    assert(call_req(&env, NETSTACK_OP_SOCKET_CREATE, &r, &out) == NETSTACK_IPC_ERR_DENIED);

    /* Wrong scope capability. */
    env = make_env(ALICE_ID, WRONGSCOPE_CAP, ALICE_REPLY_CAP);
    assert(call_req(&env, NETSTACK_OP_SOCKET_CREATE, &r, &out) == NETSTACK_IPC_ERR_DENIED);

    /* Invalid reply capability (no endpoint-send right). */
    env = make_env(ALICE_ID, ALICE_SERVICE_CAP, BAD_REPLY_CAP);
    assert(call_req(&env, NETSTACK_OP_SOCKET_CREATE, &r, &out) == NETSTACK_IPC_ERR_DENIED);

    /* Missing reply capability field. */
    env = make_env(ALICE_ID, ALICE_SERVICE_CAP, ALICE_REPLY_CAP);
    env.valid_fields &= ~BH_IPC_ENVELOPE_F_REPLY_SEND_CAP;
    assert(call_req(&env, NETSTACK_OP_SOCKET_CREATE, &r, &out) == NETSTACK_IPC_ERR_DENIED);

    /* Malformed contract header. */
    env = make_env(ALICE_ID, ALICE_SERVICE_CAP, ALICE_REPLY_CAP);
    bharat_ipc_contract_header_t bad = make_hdr(NETSTACK_OP_SOCKET_CREATE);
    bad.interface_version = 99u;
    assert(netstack_native_dispatch(&g_svc, &env, &bad, &r, &out) == NETSTACK_IPC_ERR_INVALID);
    bad = make_hdr(NETSTACK_OP_SOCKET_CREATE);
    bad.payload_size = 8u;
    assert(netstack_native_dispatch(&g_svc, &env, &bad, &r, &out) == NETSTACK_IPC_ERR_INVALID);
    bad = make_hdr(999u);
    assert(netstack_native_dispatch(&g_svc, &env, &bad, &r, &out) == NETSTACK_IPC_ERR_INVALID);

    /* Valid capability succeeds. */
    env = make_env(ALICE_ID, ALICE_SERVICE_CAP, ALICE_REPLY_CAP);
    assert(call_req(&env, NETSTACK_OP_SOCKET_CREATE, &r, &out) == NETSTACK_IPC_OK);
    assert(out.sock_id >= 0 && out.generation > 0u);
}

static void test_authority_and_ownership(void) {
    setup();
    netstack_compact_resp_t out;

    /* Unauthorized socket creation: Eve lacks CREATE. */
    assert(op_create(EVE_ID, EVE_SERVICE_CAP, NETSTACK_PROTO_TCP, &out) == NETSTACK_IPC_ERR_DENIED);
    assert(op_create(ALICE_ID, ALICE_SERVICE_CAP, NETSTACK_PROTO_TCP, &out) == NETSTACK_IPC_OK);
    int32_t sid = out.sock_id;
    uint32_t gen = out.generation;
    assert(op_bind(ALICE_ID, ALICE_SERVICE_CAP, sid, gen, LOOP_IP, 44000u) == NETSTACK_IPC_OK);

    /* Cross-client socket access denied (64-bit identity not truncated). */
    netstack_compact_req_t r;
    clear_req(&r);
    r.sock_id = (uint16_t)sid;
    r.generation = gen;
    assert(op_client(BOB_ID, BOB_SERVICE_CAP, NETSTACK_OP_SOCKET_CLOSE, &r, &out) ==
           NETSTACK_IPC_ERR_DENIED);

    /* Stale generation token denied. */
    assert(op_bind(ALICE_ID, ALICE_SERVICE_CAP, sid, gen + 1u, LOOP_IP, 44001u) ==
           NETSTACK_IPC_ERR_DENIED);

    /* No SEND right on Alice's capability denied at send even with valid socket. */
    assert(op_create(ALICE_ID, ALICE_SERVICE_CAP, NETSTACK_PROTO_TCP, &out) == NETSTACK_IPC_OK);
    int32_t sid2 = out.sock_id;
    uint32_t gen2 = out.generation;
    assert(op_bind(ALICE_ID, ALICE_SERVICE_CAP, sid2, gen2, LOOP_IP, 44002u) == NETSTACK_IPC_OK);
    add_mem_cap(0x301u, ALICE_ID);
    assert(op_register(ALICE_ID, ALICE_SERVICE_CAP, 0x301u, 64u, NETSTACK_TRANSFER_READ, &out) ==
           NETSTACK_IPC_OK);
    uint32_t token = out.transfer_id;
    assert(op_send(ALICE_ID, NOSEND_CAP, sid2, gen2, LOOP_IP, 44003u, token, 0u, 4u, &out) ==
           NETSTACK_IPC_ERR_DENIED);
    assert(op_release(ALICE_ID, ALICE_SERVICE_CAP, token) == NETSTACK_IPC_OK);
}

static void test_buffer_security(void) {
    setup();
    netstack_compact_resp_t out;

    add_mem_cap(0x301u, ALICE_ID);
    add_mem_cap(0x302u, BOB_ID);
    add_mem_cap(0x303u, ALICE_ID);
    revoke_mem_cap(0x302u);
    add_mem_cap(0x302u, BOB_ID); /* separate cap for bob, active; revoke below after use */

    /* Registration requires valid capability and rights. */
    assert(op_register(ALICE_ID, ALICE_SERVICE_CAP, 0x399u, 64u, NETSTACK_TRANSFER_READ, &out) ==
           NETSTACK_IPC_ERR_DENIED);
    assert(op_register(ALICE_ID, ALICE_SERVICE_CAP, 0x301u, 0u, NETSTACK_TRANSFER_READ, &out) ==
           NETSTACK_IPC_ERR_INVALID);
    assert(op_register(ALICE_ID, ALICE_SERVICE_CAP, 0x301u, 64u, 0u, &out) ==
           NETSTACK_IPC_ERR_INVALID);
    assert(op_register(ALICE_ID, ALICE_SERVICE_CAP, 0x301u, 64u, NETSTACK_TRANSFER_READ, &out) ==
           NETSTACK_IPC_OK);
    uint32_t alice_token = out.transfer_id;
    assert(alice_token != 0u);

    /* Bob cannot access Alice's token. */
    assert(netstack_transfer_service_read(BOB_ID, alice_token, 0u, (uint8_t[8]){0}, 8u) ==
           NETSTACK_IPC_ERR_DENIED);
    assert(op_release(BOB_ID, BOB_SERVICE_CAP, alice_token) == NETSTACK_IPC_ERR_DENIED);

    /* Out-of-bounds offset and overflow rejected. */
    uint8_t tmp[8];
    assert(netstack_transfer_service_read(ALICE_ID, alice_token, 60u, tmp, 8u) ==
           NETSTACK_IPC_ERR_INVALID);
    assert(netstack_transfer_service_read(ALICE_ID, alice_token, 0u, tmp, 65u) ==
           NETSTACK_IPC_ERR_INVALID);
    assert(netstack_transfer_validate(ALICE_ID, alice_token, 0xFFFFu, 2u, NETSTACK_TRANSFER_READ) ==
           NETSTACK_IPC_ERR_INVALID);
    /* Wrong access direction. */
    assert(netstack_transfer_service_write(ALICE_ID, alice_token, 0u, tmp, 4u) ==
           NETSTACK_IPC_ERR_DENIED);

    /* Stale token rejected after release. */
    assert(op_release(ALICE_ID, ALICE_SERVICE_CAP, alice_token) == NETSTACK_IPC_OK);
    assert(netstack_transfer_service_read(ALICE_ID, alice_token, 0u, tmp, 4u) ==
           NETSTACK_IPC_ERR_STATE);

    /* Revoked transfer capability fails closed and invalidates the slot. */
    add_mem_cap(0x304u, ALICE_ID);
    assert(op_register(ALICE_ID, ALICE_SERVICE_CAP, 0x304u, 32u, NETSTACK_TRANSFER_READ, &out) ==
           NETSTACK_IPC_OK);
    uint32_t rev_token = out.transfer_id;
    revoke_mem_cap(0x304u);
    assert(netstack_transfer_service_read(ALICE_ID, rev_token, 0u, tmp, 4u) ==
           NETSTACK_IPC_ERR_DENIED);
    assert(netstack_transfer_service_read(ALICE_ID, rev_token, 0u, tmp, 4u) ==
           NETSTACK_IPC_ERR_STATE);
}

static void test_startup_identity(void) {
    /* Missing startup data fails closed. */
    netstack_service_identity_t id;
    assert(netstack_runtime_identity_from_startup(NULL, &id) != 0);

    bharat_user_startup_t startup;
    memset(&startup, 0, sizeof(startup));
    startup.abi_version = 1u;
    startup.struct_size = (uint32_t)sizeof(startup);
    assert(netstack_runtime_identity_from_startup(&startup, &id) != 0);

    startup.bootstrap.boot_session_id = 0x42ULL;
    startup.bootstrap.self_process_cap = 0u;
    assert(netstack_runtime_identity_from_startup(&startup, &id) != 0);

    startup.bootstrap.self_process_cap = 7u;
    assert(netstack_runtime_identity_from_startup(&startup, &id) == 0);
    assert(id.boot_session_id == 0x42ULL);
    assert(id.service_id == BHARAT_SERVICE_NETSTACK);

    /* Runtime init rejects missing identity. */
    netstack_runtime_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.identity = TEST_ID;
    cfg.identity.boot_session_id = 0ULL;
    netstack_runtime_t rt;
    assert(netstack_runtime_init(&rt, &cfg) != 0);
    assert(netstack_runtime_init(NULL, &cfg) != 0);

    /* Unbound network backend: init succeeds, external readiness stays false. */
    setup();
    assert(netstack_runtime_external_ready(&g_rt) == false);
    int32_t w = netstack_runtime_step(&g_rt, 4u);
    assert(w >= 0);
    assert(netstack_runtime_external_ready(&g_rt) == false);

    /* A backend advertised without a real poll callback is rejected. */
    cfg = (netstack_runtime_config_t){0};
    cfg.identity = TEST_ID;
    cfg.external_backend.poll = NULL;
    cfg.external_backend.ctx = (void *)0x1;
    assert(netstack_runtime_init(&rt, &cfg) != 0);
}

/* Capture output hook for deterministic timeout/timer test without loopback. */
typedef struct {
    int count;
} capture_t;
static capture_t g_cap;
static int capture_hook(netbuf_t *nb, uint32_t src_ip, uint32_t dst_ip, void *ctx) {
    (void)nb; (void)src_ip; (void)dst_ip; (void)ctx;
    g_cap.count++;
    return 0;
}

static void test_timer_progress_bounded_loop(void) {
    setup();
    /* Configure a real TCP send path with a synthetic output hook so the
     * retransmission timer is exercised through the service runtime step. */
    tcp_set_output_hook(capture_hook, NULL);
    g_cap.count = 0;

    netstack_compact_resp_t out;
    assert(op_create(ALICE_ID, ALICE_SERVICE_CAP, NETSTACK_PROTO_TCP, &out) == NETSTACK_IPC_OK);
    int32_t sid = out.sock_id;
    uint32_t gen = out.generation;
    assert(op_bind(ALICE_ID, ALICE_SERVICE_CAP, sid, gen, LOCAL_IP, 45000u) == NETSTACK_IPC_OK);
    assert(tcp_set_retx_config(sid, 100u, 1u) == 0);

    /* Connect leaves SYN pending in the retransmission pool. */
    assert(op_connect(ALICE_ID, ALICE_SERVICE_CAP, sid, gen, PEER_IP, 1883u, &out) ==
           NETSTACK_IPC_ERR_AGAIN);
    assert(g_cap.count == 1);

    /* Idle loop must expose the timer deadline instead of spinning. */
    uint64_t wait_ms = netstack_runtime_next_wait_ms(&g_rt);
    assert(wait_ms != UINT64_MAX && wait_ms <= 100u);

    g_now_ms += 100u;
    int32_t work = netstack_runtime_step(&g_rt, 8u);
    assert(work >= 1); /* retransmission timer progressed while IPC idle */
    assert(g_cap.count == 2);

    g_now_ms += 400u;
    assert(netstack_runtime_step(&g_rt, 8u) >= 1);
    assert(tcp_get_state(sid) == TCP_STATE_CLOSED);
    assert(op_connect(ALICE_ID, ALICE_SERVICE_CAP, sid, gen, PEER_IP, 1883u, &out) ==
           NETSTACK_IPC_ERR_TIMEOUT);
    tcp_set_output_hook(NULL, NULL);

    /* Bounded deferred loopback queue and bounded drain. */
    setup();
    uint8_t junk[8] = {0};
    for (int i = 0; i < 8; i++) {
        netbuf_t nb;
        netbuf_init(&nb);
        uint8_t *p = netbuf_put(&nb, sizeof(junk));
        assert(p != NULL);
        memcpy(p, junk, sizeof(junk));
        assert(loopback_tx(&nb) == 0);
    }
    assert(loopback_pending() == 8u);
    netbuf_t extra;
    netbuf_init(&extra);
    netbuf_put(&extra, sizeof(junk));
    assert(loopback_tx(&extra) == -1); /* bounded, explicit failure */
    assert(loopback_pending() == 8u);

    int32_t drained = netstack_runtime_step(&g_rt, 2u);
    assert(drained == 2);
    assert(loopback_pending() == 6u);
    /* Budget above cap is clamped by the runtime, never unbounded. */
    (void)netstack_runtime_step(&g_rt, 100000u);
}

static void drain_steps(int max_steps) {
    for (int i = 0; i < max_steps && loopback_pending() > 0u; i++) {
        (void)netstack_runtime_step(&g_rt, 8u);
    }
    assert(loopback_pending() == 0u);
}

static void test_loopback_native_stream(void) {
    setup();

    netstack_compact_resp_t out;
    /* Alice listens on TCP loopback. */
    assert(op_create(ALICE_ID, ALICE_SERVICE_CAP, NETSTACK_PROTO_TCP, &out) == NETSTACK_IPC_OK);
    int32_t listen_sid = out.sock_id;
    uint32_t listen_gen = out.generation;
    assert(op_bind(ALICE_ID, ALICE_SERVICE_CAP, listen_sid, listen_gen, LOOP_IP, 47000u) ==
           NETSTACK_IPC_OK);
    assert(op_listen(ALICE_ID, ALICE_SERVICE_CAP, listen_sid, listen_gen, 4u) == NETSTACK_IPC_OK);

    /* Bob connects through loopback; connect initiation reports AGAIN. */
    assert(op_create(BOB_ID, BOB_SERVICE_CAP, NETSTACK_PROTO_TCP, &out) == NETSTACK_IPC_OK);
    int32_t cli_sid = out.sock_id;
    uint32_t cli_gen = out.generation;
    assert(op_bind(BOB_ID, BOB_SERVICE_CAP, cli_sid, cli_gen, LOOP_IP, 47001u) == NETSTACK_IPC_OK);
    assert(op_connect(BOB_ID, BOB_SERVICE_CAP, cli_sid, cli_gen, LOOP_IP, 47000u, &out) ==
           NETSTACK_IPC_ERR_AGAIN);

    /* Deferred loopback delivers handshake without synchronous reentrancy. */
    drain_steps(16);
    assert(op_connect(BOB_ID, BOB_SERVICE_CAP, cli_sid, cli_gen, LOOP_IP, 47000u, &out) ==
           NETSTACK_IPC_OK);

    netstack_compact_resp_t acc;
    assert(op_accept(ALICE_ID, ALICE_SERVICE_CAP, listen_sid, listen_gen, &acc) ==
           NETSTACK_IPC_OK);
    int32_t srv_sid = acc.sock_id;
    uint32_t srv_gen = acc.generation;
    assert(acc.peer_addr == LOOP_IP && acc.peer_port == 47001u);

    /* Register bounded transfer buffers: Bob sends, Alice receives. */
    add_mem_cap(0x311u, BOB_ID);
    add_mem_cap(0x312u, ALICE_ID);
    assert(op_register(BOB_ID, BOB_SERVICE_CAP, 0x311u, 512u, NETSTACK_TRANSFER_READ, &out) ==
           NETSTACK_IPC_OK);
    uint32_t tx_token = out.transfer_id;
    assert(op_register(ALICE_ID, ALICE_SERVICE_CAP, 0x312u, 512u, NETSTACK_TRANSFER_WRITE, &out) ==
           NETSTACK_IPC_OK);
    uint32_t rx_token = out.transfer_id;

    /* Stream data + partial receive. */
    uint8_t pattern[512];
    fill_pattern(pattern, sizeof(pattern), 3u);
    assert(netstack_transfer_client_write(BOB_ID, tx_token, 0u, pattern, 100u) == NETSTACK_IPC_OK);
    assert(op_send(BOB_ID, BOB_SERVICE_CAP, cli_sid, cli_gen, LOOP_IP, 47000u,
                   tx_token, 0u, 100u, &out) == NETSTACK_IPC_OK);
    assert(out.data_len == 100u);
    drain_steps(8);

    uint8_t got[256];
    memset(got, 0, sizeof(got));
    assert(op_recv(ALICE_ID, ALICE_SERVICE_CAP, srv_sid, srv_gen, rx_token, 0u, 64u, &out) ==
           NETSTACK_IPC_OK);
    assert(out.data_len == 64u);
    assert(netstack_transfer_client_read(ALICE_ID, rx_token, 0u, got, 64u) == NETSTACK_IPC_OK);
    assert(memcmp(got, pattern, 64u) == 0);

    assert(op_recv(ALICE_ID, ALICE_SERVICE_CAP, srv_sid, srv_gen, rx_token, 64u, 64u, &out) ==
           NETSTACK_IPC_OK);
    assert(out.data_len == 36u);
    assert(netstack_transfer_client_read(ALICE_ID, rx_token, 64u, got, 36u) == NETSTACK_IPC_OK);
    assert(memcmp(got, pattern + 64u, 36u) == 0);
    assert(op_recv(ALICE_ID, ALICE_SERVICE_CAP, srv_sid, srv_gen, rx_token, 0u, 32u, &out) ==
           NETSTACK_IPC_ERR_AGAIN);

    /* Partial send larger than the 256-byte IPC payload bound. */
    uint8_t big[300];
    fill_pattern(big, sizeof(big), 4u);
    assert(netstack_transfer_client_write(BOB_ID, tx_token, 0u, big, sizeof(big)) == NETSTACK_IPC_OK);
    assert(op_send(BOB_ID, BOB_SERVICE_CAP, cli_sid, cli_gen, LOOP_IP, 47000u,
                   tx_token, 0u, 300u, &out) == NETSTACK_IPC_OK);
    assert(out.data_len == NETSTACK_IPC_MAX_PAYLOAD);
    assert(op_send(BOB_ID, BOB_SERVICE_CAP, cli_sid, cli_gen, LOOP_IP, 47000u,
                   tx_token, 256u, 44u, &out) == NETSTACK_IPC_OK);
    assert(out.data_len == 44u);
    drain_steps(8);

    uint8_t assembled[300];
    uint16_t got_len = 0;
    while (got_len < sizeof(assembled)) {
        uint16_t want = (uint16_t)(sizeof(assembled) - got_len);
        if (want > 200u) want = 200u;
        assert(op_recv(ALICE_ID, ALICE_SERVICE_CAP, srv_sid, srv_gen, rx_token, 0u, want, &out) ==
               NETSTACK_IPC_OK);
        assert(out.data_len > 0u && out.data_len <= want);
        assert(netstack_transfer_client_read(ALICE_ID, rx_token, 0u, got, out.data_len) ==
               NETSTACK_IPC_OK);
        memcpy(assembled + got_len, got, out.data_len);
        got_len = (uint16_t)(got_len + out.data_len);
    }
    assert(got_len == sizeof(big));
    assert(memcmp(assembled, big, sizeof(big)) == 0);

    /* Backpressure/bounded queue: sends without draining eventually fail
     * explicitly with data_len == 0, never silently lose accepted bytes. */
    bool saw_explicit_failure = false;
    for (int i = 0; i < 16; i++) {
        int32_t st = op_send(BOB_ID, BOB_SERVICE_CAP, cli_sid, cli_gen, LOOP_IP, 47000u,
                             tx_token, 0u, 4u, &out);
        if (st != NETSTACK_IPC_OK) {
            assert(st == NETSTACK_IPC_ERR_AGAIN || st == NETSTACK_IPC_ERR_TRANSPORT);
            assert(out.data_len == 0u);
            saw_explicit_failure = true;
            break;
        }
    }
    assert(saw_explicit_failure);
    drain_steps(32);
    /* Drain whatever was accepted before failure. */
    while (op_recv(ALICE_ID, ALICE_SERVICE_CAP, srv_sid, srv_gen, rx_token, 0u, 64u, &out) ==
           NETSTACK_IPC_OK) {
        assert(out.data_len > 0u);
    }

    /* Drain any window-update ACKs before starting the orderly close. */
    drain_steps(16);

    /* Buffered data is delivered before orderly EOF. */
    uint8_t tail[10];
    fill_pattern(tail, sizeof(tail), 5u);
    assert(netstack_transfer_client_write(BOB_ID, tx_token, 0u, tail, sizeof(tail)) == NETSTACK_IPC_OK);
    assert(op_send(BOB_ID, BOB_SERVICE_CAP, cli_sid, cli_gen, LOOP_IP, 47000u,
                   tx_token, 0u, sizeof(tail), &out) == NETSTACK_IPC_OK);
    assert(op_close(BOB_ID, BOB_SERVICE_CAP, cli_sid, cli_gen) == NETSTACK_IPC_OK);
    /* Deliver exactly the queued DATA then FIN to the server; leave the server's
     * ACK queued so it is not sent to the already-closed client tuple. */
    assert(loopback_drain(2u) == 2);

    memset(got, 0, sizeof(got));
    assert(op_recv(ALICE_ID, ALICE_SERVICE_CAP, srv_sid, srv_gen, rx_token, 0u, 64u, &out) ==
           NETSTACK_IPC_OK);
    assert(out.data_len == sizeof(tail));
    assert(netstack_transfer_client_read(ALICE_ID, rx_token, 0u, got, out.data_len) ==
           NETSTACK_IPC_OK);
    assert(memcmp(got, tail, sizeof(tail)) == 0);
    assert(op_recv(ALICE_ID, ALICE_SERVICE_CAP, srv_sid, srv_gen, rx_token, 0u, 64u, &out) ==
           NETSTACK_IPC_ERR_EOF);

    assert(op_close(ALICE_ID, ALICE_SERVICE_CAP, srv_sid, srv_gen) == NETSTACK_IPC_OK);
    assert(op_close(ALICE_ID, ALICE_SERVICE_CAP, listen_sid, listen_gen) == NETSTACK_IPC_OK);

    /* Connection timeout through the service while idle. Use the deterministic
     * output hook so no synthetic RST is delivered by the loopback queue. */
    setup();
    tcp_set_output_hook(capture_hook, NULL);
    g_cap.count = 0;
    assert(op_create(BOB_ID, BOB_SERVICE_CAP, NETSTACK_PROTO_TCP, &out) == NETSTACK_IPC_OK);
    int32_t t_sid = out.sock_id;
    uint32_t t_gen = out.generation;
    assert(op_bind(BOB_ID, BOB_SERVICE_CAP, t_sid, t_gen, LOCAL_IP, 47002u) == NETSTACK_IPC_OK);
    assert(tcp_set_retx_config(t_sid, 100u, 1u) == 0);
    assert(op_connect(BOB_ID, BOB_SERVICE_CAP, t_sid, t_gen, PEER_IP, 47999u, &out) ==
           NETSTACK_IPC_ERR_AGAIN);
    g_now_ms += 100u;
    assert(netstack_runtime_step(&g_rt, 8u) >= 1);
    g_now_ms += 400u;
    assert(netstack_runtime_step(&g_rt, 8u) >= 1);
    assert(op_connect(BOB_ID, BOB_SERVICE_CAP, t_sid, t_gen, PEER_IP, 47999u, &out) ==
           NETSTACK_IPC_ERR_TIMEOUT);
    tcp_set_output_hook(NULL, NULL);
    loopback_set_deferred(0);
}

int main(void) {
    test_envelope_validation();
    test_authority_and_ownership();
    test_buffer_security();
    test_startup_identity();
    test_timer_progress_bounded_loop();
    test_loopback_native_stream();
    printf("ALL test_netstack_native_service tests PASSED\n");
    return 0;
}
