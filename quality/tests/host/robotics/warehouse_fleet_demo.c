#include <stdio.h>
#include <string.h>

#include "core/stacks/robotics/fleet_warehouse.h"

int main(int argc, char **argv)
{
    bh_fleet_warehouse_result_t result;
    uint32_t seed = 1234u;
    uint64_t min_steps = 10000ull;
    bh_status_t status;

    if (argc > 1 && argv[1] != 0) {
        unsigned long value = 0ul;
        if (sscanf(argv[1], "%lu", &value) == 1 && value > 0ul) {
            seed = (uint32_t)value;
        }
    }
    if (argc > 2 && argv[2] != 0) {
        unsigned long long value = 0ull;
        if (sscanf(argv[2], "%llu", &value) == 1 && value >= 10000ull) {
            min_steps = (uint64_t)value;
        }
    }
    status = bh_fleet_warehouse_demo(seed, min_steps, &result);
    if (status != BH_OK) {
        printf("{\"error\":\"warehouse_demo_failed\",\"status\":%d}\n", (int)status);
        return 1;
    }
    printf("{\"seed\":%u,\"robots\":%u,\"missions_submitted\":%u,"
           "\"missions_completed\":%u,\"missions_failed\":%u,"
           "\"failure_scenarios\":%u,\"recovery_events\":%u,"
           "\"obstacle_events\":%u,\"charging_contention_events\":%u,"
           "\"oracle_violations\":%u,\"steps_executed\":%llu,"
           "\"minimum_steps\":%llu,\"memory_fleet_bytes\":%llu,"
           "\"memory_robot_bytes\":%llu,\"memory_oracle_bytes\":%llu,"
           "\"total_moves\":%u,\"replans\":%u,\"reservation_conflicts\":%u,"
           "\"deadlocks_detected\":%u,\"deadlock_recoveries\":%u,"
           "\"jobs_interrupted\":%u,\"jobs_reassigned\":%u,"
           "\"mission_timeouts\":%u,\"idle_steps\":%llu,"
           "\"wait_steps\":%llu,\"mission_completion_steps_sum\":%llu,"
           "\"coordinator_time_us\":%llu,\"checksum\":%u}\n",
           result.seed, result.robots, result.missions_submitted,
           result.missions_completed, result.missions_failed,
           result.failure_scenarios, result.recovery_events,
           result.obstacle_events, result.charging_contention_events,
           result.oracle_violations,
           (unsigned long long)result.steps_executed,
           (unsigned long long)result.minimum_steps,
           (unsigned long long)result.memory_fleet_bytes,
           (unsigned long long)result.memory_robot_bytes,
           (unsigned long long)result.memory_oracle_bytes,
           result.metrics.total_moves, result.metrics.replans,
           result.metrics.reservation_conflicts,
           result.metrics.deadlocks_detected,
           result.metrics.deadlock_recoveries,
           result.metrics.jobs_interrupted,
           result.metrics.jobs_reassigned,
           result.metrics.mission_timeouts,
           (unsigned long long)result.metrics.robot_idle_steps,
           (unsigned long long)result.metrics.total_wait_steps,
           (unsigned long long)result.metrics.mission_completion_steps_sum,
           (unsigned long long)result.metrics.coordinator_time_us,
           result.final_checksum);
    return result.oracle_violations == 0u ? 0 : 1;
}
