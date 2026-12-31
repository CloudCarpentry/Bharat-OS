#ifndef BHARAT_INIT_MACHINE_H
#define BHARAT_INIT_MACHINE_H

#include <stdint.h>

/* For a product with real-time and other programs. Starts machine_supervisor on a CPU for real-time
 * programs and gives it its time budget. Before, checks that the machine runs on, and that the name
 * service and the process manager answer, while other programs take all the time that they can get.
 * Reports USER_INIT: MACHINE_RUNS, or USER_INIT: VM_CLIENT_FAILED and the step. */
void init_start_machine(uint32_t namesvc_cap, uint32_t process_manager_cap);

#endif
