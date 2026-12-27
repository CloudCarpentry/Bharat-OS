#ifndef BHARAT_TELEPHONY_SERVICE_IPC_H
#define BHARAT_TELEPHONY_SERVICE_IPC_H

#include "sim_cellular_service.h"

#define BH_TEL_MAX_CLIENTS 16U
#define BH_TEL_MAX_WIRE_PAYLOAD 256U

typedef struct bh_tel_client_acl_entry {
    uint64_t sender_pid;
    uint32_t granted_caps;
    uint8_t  active;
    uint8_t  reserved[3];
} bh_tel_client_acl_entry_t;

typedef struct bh_tel_server {
    bh_sim_cellular_service_t sim;
    bh_tel_client_acl_entry_t acl[BH_TEL_MAX_CLIENTS];
    uint8_t running;
    uint8_t reserved[3];
} bh_tel_server_t;

bh_tel_status_t bh_tel_server_init(bh_tel_server_t *srv,
                                   bh_modem_clock_ms_fn clock_ms,
                                   void *clock_ctx);

/* Registers kernel-verified caller PID capability rights (never client-supplied) */
bh_tel_status_t bh_tel_server_grant_client(bh_tel_server_t *srv,
                                           uint64_t sender_pid,
                                           uint32_t caps);

void bh_tel_server_revoke_client(bh_tel_server_t *srv, uint64_t sender_pid);

/* Authenticates caller by kernel-derived sender_pid and enforces response bounds */
bh_tel_status_t bh_tel_server_handle_request(bh_tel_server_t *srv,
                                             uint64_t kernel_sender_pid,
                                             const bh_tel_msg_header_t *req_hdr,
                                             const void *req_payload,
                                             uint32_t req_len,
                                             bh_tel_msg_header_t *resp_hdr,
                                             void *resp_payload,
                                             uint32_t resp_cap,
                                             uint32_t *resp_len);

#endif /* BHARAT_TELEPHONY_SERVICE_IPC_H */
