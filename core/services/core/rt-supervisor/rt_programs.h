#ifndef BHARAT_RT_PROGRAMS_H
#define BHARAT_RT_PROGRAMS_H

#include <stdbool.h>
#include <stdint.h>
#include <bharat/uapi/init/bootstrap.h>

/* Starting, hearing and ending programs, for rt-supervisor and machine_supervisor */
typedef struct {
    uint64_t process_id;
    uint32_t process_cap;
    uint32_t event_cap;
    uint32_t send_cap;
} rt_program_t;

/* Before all others: what the kernel told the supervisor at its start */
void rt_programs_begin(const bharat_bootstrap_info_t *boot);

void rt_log(const char *msg);
/* The text has "0000" where the number goes */
void rt_log_number(char *text, uint32_t number);
uint64_t rt_now_ns(void);
/* Up to 4 seconds: the 32-bit builds have no 64-bit division */
uint32_t rt_ns_to_ms(uint64_t ns);
void rt_sleep(uint32_t ticks);
long rt_invoke(uint32_t cap, uint32_t opcode, const void *arg0, void *arg1);
uint32_t rt_bootstrap_cap(void);
/* An operation of the supervisor's bootstrap authority */
long rt_bootstrap(uint32_t opcode, uintptr_t arg0, void *arg1);

/* on_cpu is BH_BOOTSTRAP_ON_CPU(), or 0 for the supervisor's own CPU. */
bool rt_launch(uint32_t role, uint32_t on_cpu, rt_program_t *out);
/* id: what the program finds as its service id */
bool rt_launch_module(const char *module, uint32_t id, bool can_launch, uint32_t on_cpu, rt_program_t *out);
uint32_t rt_self_process_cap(void);
/* The CPU on which the supervisor and the programs that it launches with on_cpu 0 live */
uint32_t rt_home_cpu(void);
/* A CPU for background work: the home, or another one where the home takes none. The home too if the
 * kernel does not say. */
uint32_t rt_background_cpu(void);
/* Gives a program of this CPU a time budget and then a real-time priority. Changes nothing where the
 * product does not require budgets. False if the CPU has not so much left. */
bool rt_admit(const rt_program_t *program, uint32_t priority, uint32_t budget_us, uint32_t period_us);
/* In how many periods it used that budget up, 0 if it has none */
uint32_t rt_budget_used_up(const rt_program_t *program);
/* In how many periods its work was not done at the end, 0 if it never says when it is */
uint32_t rt_missed_deadlines(const rt_program_t *program);
/* How many of the periods with a used-up budget were because a service worked for it */
uint32_t rt_loans_used_up(const rt_program_t *program);
/* False when the program does not report in time. */
bool rt_report_status(const rt_program_t *program, uint64_t ticks, uint32_t *out_type, int32_t *out_status);
bool rt_report(const rt_program_t *program, uint64_t ticks, uint32_t *out_type);
bool rt_is_running(const rt_program_t *program);
/* Only stops it, as a crash does. rt_end() is still necessary. */
bool rt_kill(const rt_program_t *program);
/* Ends the program and gives back its memory and the supervisor's handles to it. */
bool rt_end(const rt_program_t *program);

#endif
