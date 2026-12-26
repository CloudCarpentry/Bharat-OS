# Profile Model

BharatLibC defines a set of high-level profiles that dictate memory configurations, execution models, and features.

## Available Profiles

A profile is a file in `profiles/`. Two of its features change the library today:
`dynamic_allocation` (`malloc` takes memory from the kernel) and `float_printf` (`%f`, `%e`
and `%g`). The other features are declarations of intent.

| Profile | Memory model | `dynamic_allocation` | `float_printf` |
| --- | --- | --- | --- |
| `nano_mpu`, `rt_safe` | MPU | off | off |
| `embedded_mmulite` | MMU-Lite | on | off |
| `edge_posix` | MMU-Lite | on | on |
| `hosted_desktop`, `cloud_vm_base` | MMU | on | on |
| `host_test` | build machine | on | on |

A Bharat-OS build uses `hosted_desktop` with the memory model of the target.
