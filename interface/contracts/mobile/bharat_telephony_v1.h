#ifndef BHARAT_TELEPHONY_V1_H
#define BHARAT_TELEPHONY_V1_H

/*
 * Bharat-OS Native Telephony IPC Contract v1
 *
 * Pure architecture-neutral, fixed-width wire structures for capability-mediated
 * userland telephony services. Contains no pointers and no raw SIM secrets.
 */

#include <stdint.h>

#define BH_TELEPHONY_ABI_VERSION 1U
#define BH_TELEPHONY_SERVICE_NAME "mobile.telephony"
#define BHARAT_SERVICE_TELEPHONY_V1 0x4D4F4201U

#define BH_TEL_MAX_NUMBER_LEN 32U
#define BH_TEL_MAX_SMS_LEN    160U
#define BH_TEL_MAX_OP_LEN     32U
#define BH_TEL_MAX_APN_LEN    32U
#define BH_TEL_MAX_MODEM_LEN  32U

/* Capability rights bitmask required by mobile.telephony IPC endpoints */
#define BH_TEL_CAP_READ_STATE   (1U << 0)
#define BH_TEL_CAP_CALL_CONTROL (1U << 1)
#define BH_TEL_CAP_SMS_READ     (1U << 2)
#define BH_TEL_CAP_SMS_SEND     (1U << 3)
#define BH_TEL_CAP_DATA_CONTROL (1U << 4)
#define BH_TEL_CAP_RADIO_POWER  (1U << 5)
#define BH_TEL_CAP_SIM_ADMIN    (1U << 6)

typedef enum bh_tel_status {
    BH_TEL_OK = 0,
    BH_TEL_ERR_INVALID_ARG = -1,
    BH_TEL_ERR_UNAUTHORIZED = -2,
    BH_TEL_ERR_UNSUPPORTED = -3,
    BH_TEL_ERR_TIMEOUT = -4,
    BH_TEL_ERR_NO_SIM = -5,
    BH_TEL_ERR_SIM_LOCKED = -6,
    BH_TEL_ERR_AIRPLANE_MODE = -7,
    BH_TEL_ERR_NO_NETWORK = -8,
    BH_TEL_ERR_BUSY = -9,
    BH_TEL_ERR_MODEM_DOWN = -10,
    BH_TEL_ERR_MALFORMED = -11,
    BH_TEL_ERR_NOT_FOUND = -12
} bh_tel_status_t;

typedef enum bh_tel_opcode {
    BH_TEL_OP_GET_MODEM_INFO = 1,
    BH_TEL_OP_GET_SIM_STATUS = 2,
    BH_TEL_OP_UNLOCK_SIM = 3,
    BH_TEL_OP_GET_REG_STATUS = 4,
    BH_TEL_OP_GET_SIGNAL = 5,
    BH_TEL_OP_SET_AIRPLANE_MODE = 6,
    BH_TEL_OP_DIAL_CALL = 7,
    BH_TEL_OP_ANSWER_CALL = 8,
    BH_TEL_OP_HANGUP_CALL = 9,
    BH_TEL_OP_GET_CALL_STATE = 10,
    BH_TEL_OP_SEND_SMS = 11,
    BH_TEL_OP_RECV_SMS = 12,
    BH_TEL_OP_CONNECT_DATA = 13,
    BH_TEL_OP_DISCONNECT_DATA = 14,
    BH_TEL_OP_GET_DATA_SESSION = 15,
    BH_TEL_OP_RESTART_MODEM = 16,
    BH_TEL_OP_SEND_SMS_CHUNK = 17,
    BH_TEL_OP_RECV_SMS_CHUNK = 18,
    BH_TEL_OP_GRANT_CLIENT = 19,
    BH_TEL_OP_REVOKE_CLIENT = 20
} bh_tel_opcode_t;

typedef enum bh_modem_state {
    BH_MODEM_STATE_OFFLINE = 0,
    BH_MODEM_STATE_INITIALIZING = 1,
    BH_MODEM_STATE_READY = 2,
    BH_MODEM_STATE_AIRPLANE = 3,
    BH_MODEM_STATE_FAULT = 4,
    BH_MODEM_STATE_RESTARTING = 5
} bh_modem_state_t;

typedef enum bh_sim_state {
    BH_SIM_STATE_ABSENT = 0,
    BH_SIM_STATE_INSERTED = 1,
    BH_SIM_STATE_PIN_REQUIRED = 2,
    BH_SIM_STATE_PUK_REQUIRED = 3,
    BH_SIM_STATE_READY = 4,
    BH_SIM_STATE_ERROR = 5
} bh_sim_state_t;

typedef enum bh_reg_state {
    BH_REG_STATE_NOT_REGISTERED = 0,
    BH_REG_STATE_SEARCHING = 1,
    BH_REG_STATE_HOME = 2,
    BH_REG_STATE_ROAMING = 3,
    BH_REG_STATE_DENIED = 4
} bh_reg_state_t;

typedef enum bh_rat {
    BH_RAT_NONE = 0,
    BH_RAT_GSM = 1,
    BH_RAT_UMTS = 2,
    BH_RAT_LTE = 3,
    BH_RAT_NR_5G = 4
} bh_rat_t;

typedef enum bh_call_state {
    BH_CALL_STATE_IDLE = 0,
    BH_CALL_STATE_DIALING = 1,
    BH_CALL_STATE_RINGING = 2,
    BH_CALL_STATE_ACTIVE = 3,
    BH_CALL_STATE_ENDED = 4
} bh_call_state_t;

typedef enum bh_call_dir {
    BH_CALL_DIR_OUTGOING = 0,
    BH_CALL_DIR_INCOMING = 1
} bh_call_dir_t;

typedef enum bh_sms_state {
    BH_SMS_STATE_NONE = 0,
    BH_SMS_STATE_QUEUED = 1,
    BH_SMS_STATE_SENT = 2,
    BH_SMS_STATE_RECEIVED = 3,
    BH_SMS_STATE_FAILED = 4
} bh_sms_state_t;

typedef enum bh_data_state {
    BH_DATA_STATE_DISCONNECTED = 0,
    BH_DATA_STATE_CONNECTING = 1,
    BH_DATA_STATE_CONNECTED = 2,
    BH_DATA_STATE_SUSPENDED = 3
} bh_data_state_t;

typedef struct bh_tel_msg_header {
    uint32_t abi_version;
    uint32_t opcode;
    uint32_t payload_bytes;
    uint32_t seq_id;
    int32_t  status;
    uint32_t flags;
} bh_tel_msg_header_t;
_Static_assert(sizeof(bh_tel_msg_header_t) == 24U, "bh_tel_msg_header_t wire size");

typedef struct bh_modem_info {
    uint32_t state;
    uint8_t  is_simulated;
    uint8_t  airplane_mode;
    uint16_t reserved;
    uint32_t restart_count;
    char     backend_name[BH_TEL_MAX_MODEM_LEN];
} bh_modem_info_t;
_Static_assert(sizeof(bh_modem_info_t) == 44U, "bh_modem_info_t wire size");

/* Never carries raw PIN/PUK/IMSI/Ki secrets to general clients */
typedef struct bh_sim_status {
    uint32_t state;
    uint8_t  is_simulated;
    uint8_t  pin_retries_left;
    uint8_t  puk_retries_left;
    uint8_t  reserved;
    uint32_t slot_id;
} bh_sim_status_t;
_Static_assert(sizeof(bh_sim_status_t) == 12U, "bh_sim_status_t wire size");

typedef struct bh_reg_status {
    uint32_t state;
    uint32_t rat;
    uint16_t mcc;
    uint16_t mnc;
    uint8_t  is_simulated;
    uint8_t  reserved[3];
    char     operator_name[BH_TEL_MAX_OP_LEN];
} bh_reg_status_t;
_Static_assert(sizeof(bh_reg_status_t) == 48U, "bh_reg_status_t wire size");

typedef struct bh_signal_quality {
    int32_t  rssi_dbm;
    int32_t  rsrp_dbm;
    int32_t  snr_db;
    uint8_t  bars; /* 0..4 */
    uint8_t  is_simulated;
    uint16_t reserved;
} bh_signal_quality_t;
_Static_assert(sizeof(bh_signal_quality_t) == 16U, "bh_signal_quality_t wire size");

typedef struct bh_call_info {
    uint32_t call_id;
    uint32_t state;
    uint32_t direction;
    uint8_t  is_simulated;
    uint8_t  reserved[3];
    char     peer_number[BH_TEL_MAX_NUMBER_LEN];
} bh_call_info_t;
_Static_assert(sizeof(bh_call_info_t) == 48U, "bh_call_info_t wire size");

typedef struct bh_sms_message {
    uint32_t msg_id;
    uint32_t state;
    uint16_t text_len;
    uint8_t  is_simulated;
    uint8_t  reserved;
    char     peer_number[BH_TEL_MAX_NUMBER_LEN];
    char     text[BH_TEL_MAX_SMS_LEN];
} bh_sms_message_t;
_Static_assert(sizeof(bh_sms_message_t) == 204U, "bh_sms_message_t wire size");

typedef struct bh_sms_chunk {
    uint32_t msg_id;
    uint32_t state;
    uint8_t  chunk_idx;
    uint8_t  total_chunks;
    uint8_t  chunk_len;
    uint8_t  is_simulated;
    char     peer_number[BH_TEL_MAX_NUMBER_LEN];
    char     text_chunk[20];
} bh_sms_chunk_t;
_Static_assert(sizeof(bh_sms_chunk_t) == 64U, "bh_sms_chunk_t wire size");

typedef struct bh_data_session {
    uint32_t session_id;
    uint32_t state;
    uint32_t ipv4_addr;
    uint8_t  is_simulated;
    uint8_t  reserved[3];
    char     apn[BH_TEL_MAX_APN_LEN];
} bh_data_session_t;
_Static_assert(sizeof(bh_data_session_t) == 48U, "bh_data_session_t wire size");

typedef struct bh_tel_acl_grant_req {
    uint64_t target_pid;
    uint64_t target_process_object_id;
    uint32_t granted_caps;
    uint32_t reserved;
} bh_tel_acl_grant_req_t;
_Static_assert(sizeof(bh_tel_acl_grant_req_t) == 24U, "bh_tel_acl_grant_req_t wire size");

#endif /* BHARAT_TELEPHONY_V1_H */
