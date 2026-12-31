"""Virtual cellular modem simulator package (simulated only)."""

from .modem_simulator import VirtualModem, VirtualModemError, ModemState
from .scenarios import load_scenario, validate_scenario, run_scenario, list_scenarios

__all__ = [
    "VirtualModem",
    "VirtualModemError",
    "ModemState",
    "load_scenario",
    "validate_scenario",
    "run_scenario",
    "list_scenarios",
]
