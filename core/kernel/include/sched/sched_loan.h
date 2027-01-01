#ifndef BHARAT_SCHED_LOAN_H
#define BHARAT_SCHED_LOAN_H

#include <stdint.h>

/* What the scheduler and the endpoints tell each other about loans, see ADR-062 */
typedef struct {
    uint32_t endpoint; /* its place among all endpoints, plus one */
    uint32_t number;   /* valid as long as that endpoint has the same one. 0: nothing */
} sched_link_t;

typedef struct {
    uint64_t program_id; /* that pays */
    sched_link_t link;   /* to where its thread waits */
    uint32_t priority;
} sched_lender_t;

#define SCHED_LENDERS_MAX 8U /* of one thread */

#endif
