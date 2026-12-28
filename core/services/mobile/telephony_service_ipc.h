#ifndef BHARAT_TELEPHONY_SERVICE_IPC_H
#define BHARAT_TELEPHONY_SERVICE_IPC_H

#include "sim_cellular_service.h"

#define BH_TEL_MAX_CLIENTS 16U
#define BH_TEL_MAX_WIRE_PAYLOAD 256U
#define BH_TEL_MAX_SMS_SESSIONS 4U
#define BH_TEL_SMS_SESSION_TIMEOUT_MS 5000ULL

typedef struct bh_tel_client_acl_entry {
    uint64_t sender_pid;
    uint64_t process_object_id;
    uint64_t boot_session_id;
    uint32_t granted_caps;
    uint8_t  active;
    uint8_t  reserved[3];
} bh_tel_client_acl_entry_t;

typedef struct bh_tel_sms_assembly {
    uint64_t sender_pid;
    uint64_t process_object_id;
    uint64_t started_ms;
    uint32_t msg_id;
    uint8_t  active;
    uint8_t  expected_chunks;
    uint8_t  next_chunk;
    uint8_t  reserved;
    uint16_t text_len;
    char     peer_number[BH_TEL_MAX_NUMBER_LEN];
    char     text[BH_TEL_MAX_SMS_LEN];
} bh_tel_sms_assembly_t;

typedef struct bh_tel_server {
    bh_sim_cellular_service_t sim;
    bh_tel_client_acl_entry_t acl[BH_TEL_MAX_CLIENTS];
    bh_tel_sms_assembly_t sms_tx[BH_TEL_MAX_SMS_SESSIONS];
    bh_sms_message_t sms_rx_cache;
    uint8_t sms_rx_cached;
    uint8_t running;
    uint8_t reserved[2];
} bh_tel_server_t;

bh_tel_status_t bh_tel_server_init(bh_tel_server_t *srv,
                                   bh_modem_clock_ms_fn clock_ms,
                                   void *clock_ctx);

/* Registers kernel-verified caller PID capability rights (never client-supplied) */
bh_tel_status_t bh_tel_server_grant_client(bh_tel_server_t *srv,
                                           uint64_t sender_pid,
                                           uint32_t caps);

bh_tel_status_t bh_tel_server_grant_client_identity(bh_tel_server_t *srv,
                                                    uint64_t sender_pid,
                                                    uint64_t process_object_id,
                                                    uint64_t boot_session_id,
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

bh_tel_status_t bh_tel_server_handle_request_id(bh_tel_server_t *srv,
                                                uint64_t kernel_sender_pid,
                                                uint64_t process_object_id,
                                                uint64_t boot_session_id,
                                                const bh_tel_msg_header_t *req_hdr,
                                                const void *req_payload,
                                                uint32_t req_len,
                                                bh_tel_msg_header_t *resp_hdr,
                                                void *resp_payload,
                                                uint32_t resp_cap,
                                                uint32_t *resp_len);

#endif /* BHARAT_TELEPHONY_SERVICE_IPC_H */
