---
title: Robotics & Industrial Robotics Roadmap
status: Proposed
owner: Robotics Working Group
last_updated: 2026-12-28
tags:
  - roadmap
  - robotics
  - ros2
  - mixed-criticality
see_also:
  - ../MASTER-PLATFORM-ROADMAP.md
  - ../CORE-KERNEL-ROADMAP.md
  - drone.md
  - ai-compute.md
  - ../../adr/018-virtual-robotics-device-path.md
---

# Robots, Advanced Robots and Industrial Robotics Roadmap

Robotics is a flagship showcase for Bharat-OS's mixed-criticality architecture: deterministic real-time motor and safety control isolated on reserved RT cores alongside Linux/ROS 2 planning, AI vision, and graphical monitoring on GP cores — all mediated by the same capability model.

![Bharat-OS Mixed-Criticality Robotics Stack](../../assets/architecture/robotics-stack.svg)

<details>
<summary>Mermaid diagram (text fallback)</summary>

```mermaid
flowchart TB
  AI["AI & High-Level Intelligence (GP Cores)<br/>Vision · Language models · Planning · Navigation · ROS 2"]
  SVC["Robotics Services (Capability-Secured Userland)<br/>Sensor fusion · Kinematics · Motion planning · State management"]
  RT["Isolated Real-Time Control (Reserved RT Cores)<br/>Motor control · Joint limits · Feedback · Safety supervision"]
  HW["Hardware Endpoints: Motors | Encoders | Sensors | Actuators"]
  AI --> SVC --> RT --> HW
```

</details>

---

## 1. Development Work Packages

| Work Package | Development Scope |
|---|---|
| `BH-ROB-001` | Generic sensor and actuator driver contracts |
| `BH-ROB-002` | Joint and motor state services |
| `BH-ROB-003` | Robot description and configuration loader |
| `BH-ROB-004` | Kinematics, control, and estimation libraries |
| `BH-ROB-005` | DDS and ROS 2 integration |
| `BH-ROB-006` | Shared-memory sensor and camera transport |
| `BH-ROB-007` | Gazebo / Webots simulator adapters |
| `BH-ROB-008` | Robot motion and safety supervisor |
| `BH-ROB-009` | AI vision and inference accelerator integration |
| `BH-ROB-010` | Mixed-criticality robot qualification |
| `BH-ROB-011` | Multi-robot communication and fleet management |

---

## 2. Proposed Capability Packs
`robotics/basic_controller`, `robotics/industrial_arm`, `robotics/mobile_robot`, `robotics/humanoid`, `robotics/quadruped`, `robotics/warehouse`, `robotics/ai_companion`.

The same underlying services and drivers power all packs; pack configuration and application logic define the specific robot class.
