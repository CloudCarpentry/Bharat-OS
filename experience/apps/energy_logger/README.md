# Native energy logger alarm integration

The native energy logger uses the existing Modbus RTU monitor and native IPC
transport. It also executes a fixed-size industrial alarm engine during the
same real encoded-meter scenario.

The logger creates a configurable voltage rule for high and low thresholds,
hysteresis, activation/recovery debounce, acknowledgement and stuck sensor
detection. Invalid Modbus or measurement quality is recorded as
`DATA_INVALID`; it is never interpreted as a threshold alarm.

The meter simulator can be switched between normal, high, low, drift, sudden,
oscillating, stuck, invalid and disconnection scenarios over control IPC
messages. No actuator or shutdown command is implemented.

The target prints machine-verifiable alarm markers only after its scenario
checks pass:

```text
BH_IND_ALARM_ENGINE_READY
BH_IND_THRESHOLD_ALARM_PASS
BH_IND_HYSTERESIS_PASS
BH_IND_ANOMALY_DETECTION_PASS
BH_IND_INVALID_DATA_REJECTED
BH_IND_DEVICE_RECOVERY_PASS
BH_IND_EVENT_JOURNAL_PASS
BH_IND_DEMO_COMPLETE
```
