"""Virtual multi-sensor simulator, scenario replay, and sensor fault injection.

All outputs are explicitly simulated. No physical sensors, native drivers,
or hardware are required.
"""

from .trace_converter import (  # noqa: F401
    trace_to_compact,
    write_compact,
    compact_to_samples,
    sample_to_record,
)
from .sensor_simulator import (  # noqa: F401
    VirtualSensorSimulator,
    VirtualMultiSensorSimulator,
    MultiSensorSimulator,
    SensorSimulator,
    VirtualSensors,
    VirtualSensorEngine,
    VirtualClock,
    VirtualSimulationClock,
    SimulationClock,
    SensorClock,
    VirtualSensorError,
    SensorSimulatorError,
    SensorSample,
    SensorSpec,
    NativeSensorType,
)

# Optional/alias module re-exports.
try:
    from . import scenarios as scenarios  # noqa: F401
except Exception:
    pass

__all__ = [
    "VirtualSensorSimulator",
    "VirtualMultiSensorSimulator",
    "MultiSensorSimulator",
    "SensorSimulator",
    "VirtualSensors",
    "VirtualSensorEngine",
    "VirtualClock",
    "VirtualSimulationClock",
    "SimulationClock",
    "SensorClock",
    "VirtualSensorError",
    "SensorSimulatorError",
    "SensorSample",
    "SensorSpec",
]
