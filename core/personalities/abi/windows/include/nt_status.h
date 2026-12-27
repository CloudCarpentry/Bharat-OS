/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_NT_STATUS_H
#define BHARAT_NT_STATUS_H

#include <stdint.h>

/*
 * Windows NTSTATUS ABI definitions for the Bharat-OS Windows personality.
 * All status values are fixed-width 32-bit signed integers matching NT ABI.
 */
typedef int32_t nt_status_t;

#define NT_SUCCESS(st) (((nt_status_t)(st)) >= 0)

/* Success / Informational / Wait completion codes */
#define NT_STATUS_SUCCESS                   ((nt_status_t)0x00000000L)
#define NT_STATUS_WAIT_0                    ((nt_status_t)0x00000000L)
#define NT_STATUS_ABANDONED_WAIT_0          ((nt_status_t)0x00000080L)
#define NT_STATUS_USER_APC                  ((nt_status_t)0x000000C0L)
#define NT_STATUS_ALERTED                   ((nt_status_t)0x00000101L)
#define NT_STATUS_TIMEOUT                   ((nt_status_t)0x00000102L)
#define NT_STATUS_PENDING                   ((nt_status_t)0x00000103L)

/* Error status codes (0xC000xxxx) */
#define NT_STATUS_UNSUCCESSFUL              ((nt_status_t)0xC0000001L)
#define NT_STATUS_NOT_IMPLEMENTED           ((nt_status_t)0xC0000002L)
#define NT_STATUS_INVALID_INFO_CLASS        ((nt_status_t)0xC0000003L)
#define NT_STATUS_INFO_LENGTH_MISMATCH      ((nt_status_t)0xC0000004L)
#define NT_STATUS_ACCESS_VIOLATION          ((nt_status_t)0xC0000005L)
#define NT_STATUS_INVALID_HANDLE            ((nt_status_t)0xC0000008L)
#define NT_STATUS_INVALID_PARAMETER         ((nt_status_t)0xC000000DL)
#define NT_STATUS_NO_SUCH_DEVICE            ((nt_status_t)0xC000000EL)
#define NT_STATUS_NO_MEMORY                 ((nt_status_t)0xC0000017L)
#define NT_STATUS_CONFLICTING_ADDRESSES     ((nt_status_t)0xC0000018L)
#define NT_STATUS_ACCESS_DENIED             ((nt_status_t)0xC0000022L)
#define NT_STATUS_BUFFER_TOO_SMALL          ((nt_status_t)0xC0000023L)
#define NT_STATUS_OBJECT_TYPE_MISMATCH      ((nt_status_t)0xC0000024L)
#define NT_STATUS_OBJECT_NAME_NOT_FOUND     ((nt_status_t)0xC0000034L)
#define NT_STATUS_OBJECT_NAME_COLLISION     ((nt_status_t)0xC0000035L)
#define NT_STATUS_PORT_DISCONNECTED         ((nt_status_t)0xC0000037L)
#define NT_STATUS_DEVICE_BUSY               ((nt_status_t)0x80000011L)
#define NT_STATUS_INSUFFICIENT_RESOURCES    ((nt_status_t)0xC000009AL)
#define NT_STATUS_NOT_SUPPORTED             ((nt_status_t)0xC00000BBL)
#define NT_STATUS_CANCELLED                 ((nt_status_t)0xC0000120L)
#define NT_STATUS_PROCESS_IS_TERMINATING    ((nt_status_t)0xC000010AL)
#define NT_STATUS_HANDLE_NOT_CLOSABLE       ((nt_status_t)0xC0000235L)
#define NT_STATUS_DATATYPE_MISALIGNMENT     ((nt_status_t)0x80000002L)
#define NT_STATUS_INTEGER_OVERFLOW          ((nt_status_t)0xC0000095L)
#define NT_STATUS_QUOTA_EXCEEDED            ((nt_status_t)0xC0000044L)
#define NT_STATUS_MEDIA_WRITE_PROTECTED     ((nt_status_t)0xC00000A2L)
#define NT_STATUS_NOT_A_DIRECTORY           ((nt_status_t)0xC0000103L)
#define NT_STATUS_FILE_IS_A_DIRECTORY       ((nt_status_t)0xC00000BAL)
#define NT_STATUS_DISK_FULL                 ((nt_status_t)0xC000007FL)
#define NT_STATUS_RETRY                     ((nt_status_t)0xC000022DL)

/* Deterministic translation from internal Bharat-OS kstatus_t (int32_t) to NTSTATUS. */
nt_status_t nt_status_from_bh_status(int32_t status);

#endif /* BHARAT_NT_STATUS_H */
