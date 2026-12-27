/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_NT_TYPES_H
#define BHARAT_NT_TYPES_H

#include <stdint.h>
#include "nt_status.h"

/*
 * Fixed-width Windows NT ABI types for Bharat-OS.
 * No architecture-dependent long/size_t or raw kernel pointers cross the boundary.
 */

typedef uint64_t nt_handle_t;
typedef uint32_t nt_access_mask_t;
typedef int64_t  nt_large_integer_t;

/* Well-known NT pseudo-handles */
#define NT_HANDLE_NULL              ((nt_handle_t)0ULL)
#define NT_CURRENT_PROCESS_HANDLE   ((nt_handle_t)0xFFFFFFFFFFFFFFFFULL) /* (HANDLE)-1 */
#define NT_CURRENT_THREAD_HANDLE    ((nt_handle_t)0xFFFFFFFFFFFFFFFEULL) /* (HANDLE)-2 */

/* Standard NT ACCESS_MASK rights */
#define NT_DELETE                       (0x00010000U)
#define NT_READ_CONTROL                 (0x00020000U)
#define NT_WRITE_DAC                    (0x00040000U)
#define NT_WRITE_OWNER                  (0x00080000U)
#define NT_SYNCHRONIZE                  (0x00100000U)
#define NT_STANDARD_RIGHTS_REQUIRED     (0x000F0000U)
#define NT_GENERIC_READ                 (0x80000000U)
#define NT_GENERIC_WRITE                (0x40000000U)
#define NT_GENERIC_EXECUTE              (0x20000000U)
#define NT_GENERIC_ALL                  (0x10000000U)

/* Process access rights */
#define NT_PROCESS_TERMINATE            (0x0001U)
#define NT_PROCESS_CREATE_THREAD        (0x0002U)
#define NT_PROCESS_VM_OPERATION         (0x0008U)
#define NT_PROCESS_VM_READ              (0x0010U)
#define NT_PROCESS_VM_WRITE             (0x0020U)
#define NT_PROCESS_DUP_HANDLE           (0x0040U)
#define NT_PROCESS_QUERY_INFORMATION    (0x0400U)
#define NT_PROCESS_QUERY_LIMITED_INFO   (0x1000U)
#define NT_PROCESS_ALL_ACCESS           (NT_STANDARD_RIGHTS_REQUIRED | NT_SYNCHRONIZE | 0xFFFFU)

/* Thread access rights */
#define NT_THREAD_TERMINATE             (0x0001U)
#define NT_THREAD_SUSPEND_RESUME        (0x0002U)
#define NT_THREAD_GET_CONTEXT           (0x0008U)
#define NT_THREAD_SET_CONTEXT           (0x0010U)
#define NT_THREAD_QUERY_INFORMATION     (0x0040U)
#define NT_THREAD_SET_INFORMATION       (0x0020U)
#define NT_THREAD_QUERY_LIMITED_INFO    (0x0800U)
#define NT_THREAD_ALL_ACCESS            (NT_STANDARD_RIGHTS_REQUIRED | NT_SYNCHRONIZE | 0xFFFFU)

/* Event access rights */
#define NT_EVENT_QUERY_STATE            (0x0001U)
#define NT_EVENT_MODIFY_STATE           (0x0002U)
#define NT_EVENT_ALL_ACCESS             (NT_STANDARD_RIGHTS_REQUIRED | NT_SYNCHRONIZE | 0x0003U)

/* NtDuplicateObject option flags */
#define NT_DUPLICATE_CLOSE_SOURCE       (0x00000001U)
#define NT_DUPLICATE_SAME_ACCESS        (0x00000002U)
#define NT_DUPLICATE_SAME_ATTRIBUTES    (0x00000004U)

/* Event types */
typedef enum nt_event_type {
    NT_NOTIFICATION_EVENT    = 0, /* Manual-reset event */
    NT_SYNCHRONIZATION_EVENT = 1, /* Auto-reset event */
} nt_event_type_t;

/* Information classes */
#define NT_PROCESS_BASIC_INFORMATION    0U
#define NT_THREAD_BASIC_INFORMATION     0U
#define NT_OBJECT_BASIC_INFORMATION     0U

/* Client ID (Process + Thread) */
typedef struct nt_client_id {
    uint64_t unique_process;
    uint64_t unique_thread;
} nt_client_id_t;
_Static_assert(sizeof(nt_client_id_t) == 16U, "nt_client_id_t size");

/* PROCESS_BASIC_INFORMATION (64-bit ABI layout) */
typedef struct nt_process_basic_info {
    nt_status_t exit_status;
    uint32_t    reserved0;
    uint64_t    peb_base_address;
    uint64_t    affinity_mask;
    int32_t     base_priority;
    uint32_t    reserved1;
    uint64_t    unique_process_id;
    uint64_t    inherited_from_unique_process_id;
} nt_process_basic_info_t;
_Static_assert(sizeof(nt_process_basic_info_t) == 48U, "nt_process_basic_info_t size");

/* THREAD_BASIC_INFORMATION (64-bit ABI layout) */
typedef struct nt_thread_basic_info {
    nt_status_t    exit_status;
    uint32_t       reserved0;
    uint64_t       teb_base_address;
    nt_client_id_t client_id;
    uint64_t       affinity_mask;
    int32_t        priority;
    int32_t        base_priority;
} nt_thread_basic_info_t;
_Static_assert(sizeof(nt_thread_basic_info_t) == 48U, "nt_thread_basic_info_t size");

/* OBJECT_BASIC_INFORMATION subset */
typedef struct nt_object_basic_info {
    uint32_t         attributes;
    nt_access_mask_t granted_access;
    uint32_t         handle_count;
    uint32_t         pointer_count;
    uint32_t         object_type;
    uint32_t         reserved;
} nt_object_basic_info_t;
_Static_assert(sizeof(nt_object_basic_info_t) == 24U, "nt_object_basic_info_t size");

/* Bounded argument block for NtCreateThreadEx */
#define NT_THREAD_CREATE_FLAG_CREATE_SUSPENDED  (0x00000001U)

typedef struct nt_create_thread_ex_args {
    uint64_t         start_routine;
    uint64_t         argument;
    uint64_t         stack_top;
    uint64_t         stack_size;
    uint64_t         teb_va;
    uint64_t         out_handle_va;
    nt_access_mask_t desired_access;
    uint32_t         create_flags;
} nt_create_thread_ex_args_t;
_Static_assert(sizeof(nt_create_thread_ex_args_t) == 56U, "nt_create_thread_ex_args_t size");

/* Minimal userspace PEB layout */
typedef struct nt_peb_min {
    uint8_t  inherited_address_space;
    uint8_t  read_image_file_exec_options;
    uint8_t  being_debugged;
    uint8_t  bit_field;
    uint32_t reserved0;
    uint64_t image_base_address;
    uint64_t process_parameters_va;
    uint64_t process_heap_va;
    uint32_t os_major_version;
    uint32_t os_minor_version;
    uint32_t os_build_number;
    uint32_t number_of_processors;
} nt_peb_min_t;
_Static_assert(sizeof(nt_peb_min_t) == 48U, "nt_peb_min_t size");

/* Minimal userspace TEB layout with 64 inline TLS slots */
#define NT_TEB_TLS_SLOT_COUNT 64U

typedef struct nt_teb_min {
    uint64_t       exception_list_va;
    uint64_t       stack_base_va;
    uint64_t       stack_limit_va;
    uint64_t       sub_system_tib_va;
    uint64_t       fiber_data_va;
    uint64_t       arbitrary_user_pointer;
    uint64_t       self_va;
    nt_client_id_t client_id;
    uint64_t       peb_va;
    uint32_t       last_error_value;
    uint32_t       tls_expansion_reserved;
    uint64_t       tls_slots[NT_TEB_TLS_SLOT_COUNT];
} nt_teb_min_t;
_Static_assert(sizeof(nt_teb_min_t) == (88U + NT_TEB_TLS_SLOT_COUNT * 8U), "nt_teb_min_t size");

#endif /* BHARAT_NT_TYPES_H */
