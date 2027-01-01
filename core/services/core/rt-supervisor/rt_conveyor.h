#ifndef BHARAT_RT_CONVEYOR_H
#define BHARAT_RT_CONVEYOR_H

#include <stdbool.h>
#include <stdint.h>

/* The simulated conveyor: sensor hub, controller and actuator manager, supervised together.
 * A failure of one stops the belt and restarts all three, and the belt stays off until
 * somebody releases it again. */

/* Runs the belt, breaks each part in turn, and measures how long the drive stays on. False
 * if the belt did not stop, or ran again by itself. The belt runs when it returns. */
bool rt_conveyor_check(void);

/* Looks after the programs once. False if the machine has to restart. */
bool rt_conveyor_poll(void);

/* Whether the drive is on */
bool rt_conveyor_runs(void);
/* Starts the simulated machine and its programs, and runs the belt, without breaking anything */
bool rt_conveyor_start(void);
/* Releases a belt that stands, and waits for its speed */
bool rt_conveyor_run(void);
/* In how many periods a program of the machine used up its time budget. A program that then rests can
 * be too late for the next one, and the belt stops, as it should. */
uint32_t rt_conveyor_budgets_used_up(void);
/* Stops the belt, ends all programs and gives everything back */
bool rt_conveyor_end(void);

#endif
