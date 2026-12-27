#ifndef BHARAT_RT_SERVICES_H
#define BHARAT_RT_SERVICES_H

#include "rt_programs.h"
#include <service_supervision.h>

/* A program that is kept running. Its reports of the type READY are its heartbeats. */
typedef struct {
    bh_supervised_service_t supervision;
    uint32_t role;
    void (*enter_safe_state)(void); /* of a critical service */
    rt_program_t program;
    bool has_program;
} rt_service_t;

/* Looks after the services once. False if the machine has to restart. */
bool rt_services_poll(rt_service_t *services, uint32_t count);

/* Runs programs that go silent or end, and looks whether the right thing follows */
bool rt_check_supervision(void);

#endif
