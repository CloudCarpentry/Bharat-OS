#ifndef BHARAT_RT_CONVEYOR_H
#define BHARAT_RT_CONVEYOR_H

#include <stdbool.h>

/* The simulated conveyor: sensor hub, controller and actuator manager, supervised together.
 * A failure of one stops the belt and restarts all three, and the belt stays off until
 * somebody releases it again. */

/* Runs the belt, breaks each part in turn, and measures how long the drive stays on. False
 * if the belt did not stop, or ran again by itself. The belt runs when it returns. */
bool rt_conveyor_check(void);

/* Looks after the programs once. False if the machine has to restart. */
bool rt_conveyor_poll(void);

#endif
