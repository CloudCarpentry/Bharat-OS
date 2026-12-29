#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include <bharat/uapi/ipc/contract.h>
#include <bharat/uapi/ipc/status.h>
#include "netstack_ipc.h"
#include "netstack_transport.h"

/* Compile-time profile test: built once per IPC payload profile with
 * TEST_EXPECTED_ENDPOINT_MAX / TEST_EXPECT_COMPACT_FITS set by CMake. */
int main(void) {
    _Static_assert(sizeof(bharat_ipc_contract_header_t) == 56u,
                   "IPC V1 contract header size");
    _Static_assert(sizeof(netstack_ipc_req_t) == 280u,
                   "legacy netstack request wire size");
    _Static_assert(sizeof(netstack_ipc_resp_t) == 276u,
                   "legacy netstack response wire size");
    _Static_assert(sizeof(netstack_compact_req_t) <= BHARAT_IPC_CONTRACT_PAYLOAD_MAX ||
                   !TEST_EXPECT_COMPACT_FITS,
                   "compact request must fit supported profile contract payload");

    assert(BHARAT_IPC_ENDPOINT_PAYLOAD_MAX == TEST_EXPECTED_ENDPOINT_MAX);
    assert(BHARAT_IPC_CONTRACT_PAYLOAD_MAX ==
           TEST_EXPECTED_ENDPOINT_MAX - (uint32_t)sizeof(bharat_ipc_contract_header_t));

    /* Legacy full-size requests cannot fit any profile endpoint ceiling. */
    assert(sizeof(netstack_ipc_req_t) > BHARAT_IPC_ENDPOINT_PAYLOAD_MAX);
    assert(sizeof(netstack_ipc_resp_t) > BHARAT_IPC_ENDPOINT_PAYLOAD_MAX);
    assert(sizeof(netstack_ipc_req_t) > BHARAT_IPC_CONTRACT_PAYLOAD_MAX);
    assert(sizeof(netstack_ipc_resp_t) > BHARAT_IPC_CONTRACT_PAYLOAD_MAX);

    if (TEST_EXPECT_COMPACT_FITS) {
        assert(sizeof(netstack_compact_req_t) <= BHARAT_IPC_CONTRACT_PAYLOAD_MAX);
        assert(sizeof(netstack_compact_resp_t) <= BHARAT_IPC_CONTRACT_PAYLOAD_MAX);
    } else {
        /* RTOS 64-byte endpoint ceiling leaves 8 bytes of contract payload.
         * The 28-byte compact control message cannot fit; the service must
         * fail closed rather than grow kernel IPC limits. */
        assert(sizeof(netstack_compact_req_t) > BHARAT_IPC_CONTRACT_PAYLOAD_MAX);
        assert(sizeof(netstack_compact_resp_t) > BHARAT_IPC_CONTRACT_PAYLOAD_MAX);
    }

    printf("PASS: netstack IPC profile endpoint=%u contract_payload=%u "
           "legacy_req=%u legacy_resp=%u compact_req=%u compact_resp=%u fits=%d\n",
           (unsigned)BHARAT_IPC_ENDPOINT_PAYLOAD_MAX,
           (unsigned)BHARAT_IPC_CONTRACT_PAYLOAD_MAX,
           (unsigned)sizeof(netstack_ipc_req_t),
           (unsigned)sizeof(netstack_ipc_resp_t),
           (unsigned)sizeof(netstack_compact_req_t),
           (unsigned)sizeof(netstack_compact_resp_t),
           (int)TEST_EXPECT_COMPACT_FITS);
    return 0;
}
