# BH-ROB-011A Review — Multi-Robot Fleet Management, Traffic Coordination and Warehouse Automation

## Scope

Simulation-only, host-testable multi-robot fleet framework for Bharat-OS industrial
automation and warehouse robotics. No kernel scheduler, CPU/thread, GUI, syscall ABI,
motor/actuator driver or physical-robot safety claim is changed.

Added:

- `core/stacks/robotics/fleet.h`, `core/stacks/robotics/fleet.c`: fleet manager,
  traffic coordinator, mission supervisor, fault model and metrics.
- `core/stacks/robotics/fleet_oracle.h`, `core/stacks/robotics/fleet_oracle.c`:
  independent collision oracle that consumes only external robot observations.
- `core/stacks/robotics/fleet_warehouse.h`, `core/stacks/robotics/fleet_warehouse.c`:
  deterministic four-robot warehouse demonstration.
- `quality/tests/host/robotics/test_fleet_bh_rob_011a.c`: regression and
  integration tests, including 10,000-iteration oracle and determinism checks.
- `quality/tests/host/robotics/warehouse_fleet_demo.c`: machine-readable JSON
  warehouse demonstration executable.
- `quality/tests/host/CMakeLists.txt`: `host_test_fleet_bh_rob_011a` and
  `host_robotics_warehouse_demo` targets.

Reused existing components without modifying them: `bh_occupancy_grid_t`,
`bh_path_plan_a_star`/`bh_nav_mission_*`, `bh_diff_drive_inverse_kinematics` and
`bh_odometry_update_distances` from the BH-ROB-004A/004B stack.

## Architecture

- **WP1 — Fleet management.** Configurable capacity for 1–8 robots with unique
  active robot IDs. Handles are `(generation << 8) | (slot + 1)` and all robot
  operations validate the generation, so stale handles after removal or slot
  reuse fail closed. Each robot carries a caller-owned configuration, pose,
  bounded twist/wheel commands, simulated battery, status and fault. Jobs are
  held in a bounded queue (`max_jobs` up to 32); terminal slots are reused. All
  workspace is embedded in `bh_fleet_t`; no heap allocation is required.
- **WP2 — Traffic coordination.** A shared occupancy grid is the static map and
  `cell_owner[]` records dynamic robot occupancy, including failed, stopped and
  paused robots. The coordinator maintains bounded cell reservations and
  movement-transition (edge) reservations with step expiry. It arbitrates all
  movement requests against a step-start snapshot and claimed target cells, so
  opposite-direction edge traversal or two robots entering one cell in the same
  step cannot occur. Deterministic ordering uses effective priority
  (`priority + min(wait / fairness_interval, max_boost)`), wait count and robot
  slot. Head-on prevention uses claimed cells plus undirected edge reservations.
  Wait-for cycles are detected and resolved within a bounded per-leg recovery
  limit by retreating a deterministic lowest-priority victim and replanning; if
  no safe retreat exists or the bound is reached, the mission fails and the
  robot remains an obstacle.
- **WP3 — Mission management.** Job kinds: move, pickup, delivery (pickup then
  drop phase), park and charge. Jobs have explicit owned state (`FREE`, `QUEUED`,
  `ACTIVE`, `PAUSED`, `COMPLETED`, `FAILED`, `CANCELLED`), progress phase,
  attempts and timeout. Pause/resume works on active or charging robots. On
  completion, failure, cancellation or interruption, job ownership, path state,
  charger reservation and robot job slots are released.
- **WP4 — Failure handling.** Simulated unexpected/blocked obstacle (temporary
  map obstacle restored to the base map on clear), communication loss with a
  bounded stale-state window (resumes if recovered in time, otherwise requeues
  the mission), low battery (auto threshold or explicit fault), stalled robot,
  sensor/pose failure, emergency stop, charging-station contention, mission
  timeout and recovery. Failed robots stay represented as cell owners and
  refresh their cell reservations as long as they remain registered.
  Emergency stop zeros twist/wheel commands and blocks movement while keeping
  occupancy intact.
- **WP5 — Warehouse demonstration.** `bh_fleet_warehouse_demo` builds a shared
  20×16 map with shelves, multiple cross aisles/intersections, pickup and drop
  zones, two chargers, four robots and 24 jobs (delivery, pickup, move, park,
  charge). It injects a temporary obstacle, simulates communication loss and
  recovery, exercises charging contention, and runs at least 10,000 iterations
  with oracle validation on every step.
- **WP6 — Independent verification.** The oracle observes only robot IDs,
  generations, cells, poses and e-stop flags exported by the fleet. It checks:
  same-cell overlap, head-on edge swaps, swept segment separation against
  `2 * robot_radius_m`, and motion while e-stop is asserted. It does not read
  reservations, paths or coordinator decisions. The demo output includes a
  deterministic checksum, bounds and performance metrics.

## Memory and measurements

Measured on host GCC (sizes from the compiled test output):

| Item | Bytes |
|---|---:|
| `bh_fleet_t` (max configured workspace) | 94,368 |
| `bh_fleet_robot_t` (per robot) | 8,792 |
| `bh_fleet_oracle_t` | 432 |
| `bh_fleet_job_t` | 96 |
| `bh_fleet_reservation_t` | 48 |

Warehouse demo result (seed 1234, 10,000 iterations, host GCC `-O1`):

- Robots: 4; missions submitted/completed/failed: 24 / 24 / 0.
- Failure scenarios: 1; recovery events: 1; obstacle events: 1; charging
  contention events: 1.
- Oracle violations: 0 (cell overlap 0, head-on 0, separation 0, e-stop motion 0).
- Total moves: 474; replans: 4; reservation conflicts: 40; deadlocks detected: 3;
  deadlock recoveries: 3; interrupted/reassigned missions: 1 / 1.
- Idle steps: 39,426; wait steps: 40; sum of mission completion steps: 558.
- Coordinator processing time: about 10,000 µs (normal build), measured through
  `clock()` inside `bh_fleet_step`; host wall time for the 10,000-step demo was
  about 0.05 s (ASan/UBSan: about 0.31 s).
- Deterministic checksum for seed 1234: 1764595245 (same result on repeated
  runs; different seed gives a different digest).

The simulation is grid-cell discrete: one tick is one bounded coordination
step. Mission completion time and idle/waiting time are therefore expressed in
simulation steps, and coordinator time is host CPU time.

## Verification Evidence

| Gate | Command | Status |
|---|---|---|
| New fleet test (GCC normal) | `gcc ... test_fleet_bh_rob_011a.c ... && /tmp/test_fleet_011a` | PASS (0 failures) |
| New fleet test (ASan/UBSan) | same with `-fsanitize=address,undefined -fno-sanitize-recover=undefined` | PASS (0 failures) |
| Warehouse demo (GCC normal) | `gcc ... warehouse_fleet_demo.c ... && /tmp/warehouse_fleet_demo` | PASS, oracle violations 0 |
| Warehouse demo (ASan/UBSan) | same with sanitizers | PASS, oracle violations 0 |
| Existing robotics regression | `test_robotics_bh_rob_004a`, `test_robotics_bh_rob_004b`, `test_robotics_demo`, `test_robotics_control` | PASS (all 4 exit 0) |
| Repository verify gate | `python3 tools/agents/verify.py --changed-files <files>` | PASS |
| Syscall ABI checker | `python3 tools/abi/syscall_abi.py --check` | PASS |
| Diff hygiene | `git diff --check` | PASS |
| CMake host configure/build | `cmake` unavailable in environment | BLOCKED |
| Five-target QEMU matrix | QEMU/cross toolchains unavailable | BLOCKED |

## Limitations

- Simulation only; no physical robot deployment or safety certification claim.
- Grid-cell movement and synthetic battery/charging are intentionally simple and
  deterministic; no continuous dynamics claim is made.
- Fleet scheduling assigns the lowest-slot idle robot in priority/FIFO job order;
  traffic arbitration provides deterministic priority with bounded wait aging.
- If an idle or failed robot parks on the only route to a destination, missions
  fail by timeout or blocker handling as designed; there is no automatic parking
  relocation.
- Residual pre-existing warnings in `navigation.c` and `sensormgr.c` are not
  introduced by this change.
