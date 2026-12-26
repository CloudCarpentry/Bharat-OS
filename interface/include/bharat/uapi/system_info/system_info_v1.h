/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_UAPI_SYSTEM_INFO_V1_H
#define BHARAT_UAPI_SYSTEM_INFO_V1_H

#include <stdint.h>

/* What a system monitor shows. The process manager answers, and nothing here changes anything.
 * interface/idl/services/system_info_v1.bidl
 *
 * A client does not wait for the answer: it sends an endpoint of its own along with the request,
 * and the answer comes there, with the message id of the request. An endpoint that has no room is
 * left without an answer. */
#define BH_SYSTEM_INFO_NAME "system_info"
#define BH_SYSTEM_INFO_VERSION 1U

typedef enum {
    BH_SYSTEM_INFO_V1_OP_QUERY_SYSTEM = 1,
    BH_SYSTEM_INFO_V1_OP_QUERY_PROGRAM = 2,
    BH_SYSTEM_INFO_V1_OP_QUERY_DEVICE = 3,
    BH_SYSTEM_INFO_V1_OP_QUERY_BOOT_EVENT = 4,
} bh_system_info_v1_opcode_t;

typedef enum {
    BH_SYSTEM_INFO_RESULT_OK = 0,
    BH_SYSTEM_INFO_RESULT_NOT_FOUND = 1, /* there are not so many */
    BH_SYSTEM_INFO_RESULT_INVALID_ARGUMENT = 2,
} bh_system_info_result_t;

/* The request of every operation. For QUERY_SYSTEM the number is 0. */
typedef struct {
    uint32_t number;
    uint32_t reserved;
} bharat_system_info_v1_QuerySystemReq_t;
typedef bharat_system_info_v1_QuerySystemReq_t bharat_system_info_v1_QueryProgramReq_t;
typedef bharat_system_info_v1_QuerySystemReq_t bharat_system_info_v1_QueryDeviceReq_t;
typedef bharat_system_info_v1_QuerySystemReq_t bharat_system_info_v1_QueryBootEventReq_t;

typedef struct {
    uint32_t result;
    uint32_t cpus;
    uint64_t total_memory; /* bytes */
    uint64_t free_memory;
    uint32_t tick_hz;
    uint32_t busy_ticks;   /* of all CPUs together. The load is the difference of two answers */
} bharat_system_info_v1_QuerySystemResp_t;

/* A program that runs. The one after it has the number next or a higher one. */
typedef struct {
    uint32_t result;
    uint32_t next;
    uint64_t memory; /* bytes that it uses */
    char name[32];
} bharat_system_info_v1_QueryProgramResp_t;

typedef struct {
    uint32_t result;
    uint32_t vendor;
    uint32_t device;
    uint32_t class_code; /* class << 16 | subclass << 8 | interface, of the PCI specification */
} bharat_system_info_v1_QueryDeviceResp_t;

/* A step of the boot of the kernel. Long texts are cut. */
typedef struct {
    uint32_t result;
    uint32_t stage;  /* bh_boot_stage_t */
    uint32_t status; /* bh_boot_status_t */
    uint32_t reserved;
    char component[16];
    char message[40];
} bharat_system_info_v1_QueryBootEventResp_t;

_Static_assert(sizeof(bharat_system_info_v1_QuerySystemReq_t) == 8, "QuerySystemReq size");
_Static_assert(sizeof(bharat_system_info_v1_QuerySystemResp_t) == 32, "QuerySystemResp size");
_Static_assert(sizeof(bharat_system_info_v1_QueryProgramResp_t) == 48, "QueryProgramResp size");
_Static_assert(sizeof(bharat_system_info_v1_QueryDeviceResp_t) == 16, "QueryDeviceResp size");
_Static_assert(sizeof(bharat_system_info_v1_QueryBootEventResp_t) == 72, "QueryBootEventResp size");

#endif
