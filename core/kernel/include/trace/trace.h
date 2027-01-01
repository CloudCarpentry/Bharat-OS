#ifndef BHARAT_TRACE_H
#define BHARAT_TRACE_H

#include <stdint.h>
#include "bharat_config.h"

typedef enum {
    TRACE_EVENT_CTX_SWITCH,
    TRACE_EVENT_IRQ_ENTRY,
    TRACE_EVENT_IRQ_EXIT,
    TRACE_EVENT_SYSCALL,
} trace_event_type_t;

typedef struct {
    uint64_t timestamp;
    trace_event_type_t type;
    uint64_t arg1;
    uint64_t arg2;
    uint64_t arg3;
} trace_event_t;

#ifndef TRACE_BUFFER_SIZE
#ifdef BHARAT_TRACE_BUFFER_SIZE
#define TRACE_BUFFER_SIZE BHARAT_TRACE_BUFFER_SIZE
#else
#define TRACE_BUFFER_SIZE 1024
#endif
#endif

_Static_assert(TRACE_BUFFER_SIZE >= 8, "TRACE_BUFFER_SIZE must be at least 8");

typedef struct {
    trace_event_t buffer[TRACE_BUFFER_SIZE];
    uint32_t head;
    uint32_t tail;
    uint32_t dropped;
} trace_ring_t;

// Initialize tracing subsystem
void trace_init(void);

// Emit a trace event
void trace_emit(trace_event_type_t type, uint64_t a1, uint64_t a2, uint64_t a3);

// Dump trace buffer via hal_uart_puts
void trace_dump(void);

#endif
