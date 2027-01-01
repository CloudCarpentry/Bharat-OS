"""Scenario loading, validation, and runner for the virtual sensor simulator."""

from __future__ import annotations

import json
from pathlib import Path
from typing import Any, Dict, List

from .sensor_simulator import VirtualSensorSimulator


REQUIRED_SCENARIO_FIELDS = ("id", "name", "description")


def load_scenario(path: str | Path) -> Dict[str, Any]:
    p = Path(path)
    if not p.is_file():
        raise FileNotFoundError(str(p))
    text = p.read_text(encoding="utf-8")
    if p.suffix.lower() in (".yaml", ".yml"):
        try:
            import yaml
        except Exception as e:
            raise RuntimeError("PyYAML required for YAML scenarios") from e
        data = yaml.safe_load(text)
    else:
        data = json.loads(text)
    if not isinstance(data, dict):
        raise ValueError("scenario must be a JSON/YAML object")
    validate_scenario(data)
    return data


def validate_scenario(scenario: Dict[str, Any]) -> None:
    if not isinstance(scenario, dict):
        raise ValueError("scenario must be an object")
    for f in REQUIRED_SCENARIO_FIELDS:
        if f not in scenario:
            raise ValueError(f"scenario missing required field: {f}")
    if not isinstance(scenario["id"], str) or not scenario["id"]:
        raise ValueError("scenario id must be non-empty string")
    if not isinstance(scenario["name"], str):
        raise ValueError("scenario name must be string")
    if not isinstance(scenario["description"], str):
        raise ValueError("scenario description must be string")
    sensors = scenario.get("sensors", [])
    if not isinstance(sensors, list):
        raise ValueError("sensors must be a list")
    if len(sensors) > 64:
        raise ValueError("too many sensors (limit 64)")
    for s in sensors:
        if not isinstance(s, dict):
            raise ValueError("sensor entry must be an object")
        if "type" not in s and "sensor_type" not in s:
            raise ValueError("sensor entry missing type")
    events = scenario.get("events", [])
    if not isinstance(events, list):
        raise ValueError("events must be a list")
    if len(events) > 10000:
        raise ValueError("too many events (limit 10000)")
    faults = scenario.get("faults", {})
    if not isinstance(faults, dict):
        raise ValueError("faults must be an object")
    config = scenario.get("config", {})
    if not isinstance(config, dict):
        raise ValueError("config must be an object")
    seed = scenario.get("seed", 0)
    if not isinstance(seed, int):
        # allow numeric
        try:
            int(seed)
        except (TypeError, ValueError):
            raise ValueError("seed must be int")
    # duration
    dur = scenario.get("duration_ms", scenario.get("duration", None))
    if dur is not None:
        try:
            float(dur)
        except (TypeError, ValueError):
            raise ValueError("invalid duration")
    step = scenario.get("step_ms", scenario.get("step", None))
    if step is not None:
        try:
            float(step)
        except (TypeError, ValueError):
            raise ValueError("invalid step")
    # non-finite values check in sensor initial values
    for s in sensors:
        iv = s.get("initial_values", s.get("initial", None))
        if iv is not None:
            if not isinstance(iv, list):
                raise ValueError("initial_values must be a list")
            for v in iv:
                if isinstance(v, bool) or not isinstance(v, (int, float)):
                    raise ValueError("non-numeric initial value")
                if not (isinstance(v, int) or (isinstance(v, float) and (v == v and v not in (float("inf"), float("-inf"))))):
                    raise ValueError("non-finite initial value")


def run_scenario(scenario: Dict[str, Any]) -> Dict[str, Any]:
    validate_scenario(scenario)
    config = scenario.get("config", {})
    seed = int(scenario.get("seed", 0))
    sim = VirtualSensorSimulator(seed=seed)
    sim.tick_ns = int(float(config.get("tick_ns", 1_000_000)))
    sensors = scenario.get("sensors", [])
    for s in sensors:
        entry = dict(s)
        sid = entry.get("id", entry.get("sensor_id", entry.get("name")))
        stype = entry.get("type", entry.get("sensor_type", entry.get("kind")))
        kwargs = dict(entry)
        kwargs.pop("id", None)
        kwargs.pop("sensor_id", None)
        kwargs.pop("name", None)
        kwargs.pop("type", None)
        kwargs.pop("sensor_type", None)
        kwargs.pop("kind", None)
        if sid is not None:
            kwargs["id"] = sid
        if stype is not None:
            kwargs["type"] = stype
        sim.register_sensor(**kwargs)

    # faults
    faults = scenario.get("faults", {})
    if isinstance(faults, dict):
        # support per-sensor faults nested
        global_faults = {}
        for k, v in faults.items():
            if k in sim.sensors:
                sim.set_faults(v if isinstance(v, dict) else {k: v}, sensor_id=k)
            else:
                global_faults[k] = v
        sim.set_faults(global_faults)

    # true state
    if "true_state" in scenario:
        sim.set_true_state(scenario.get("true_state", {}))

    duration_ms = float(scenario.get("duration_ms", scenario.get("duration", 1000)))
    step_ms = float(scenario.get("step_ms", scenario.get("step", 10)))
    if step_ms <= 0:
        step_ms = 10.0
    # events sorted
    events = sorted(scenario.get("events", []), key=lambda e: float(e.get("at_ms", e.get("at_ns", 0) / 1e6 if "at_ns" in e else 0)))
    ei = 0
    ne = len(events)
    samples_out = []
    t_ms = 0.0
    # process events at time 0
    while ei < ne and float(events[ei].get("at_ms", events[ei].get("at_ns", 0) / 1e6 if "at_ns" in events[ei] else 0)) <= 0:
        sim._apply_event(events[ei])
        sim._events_log.append({"time_ns": sim.now_ns, "event": events[ei]})
        ei += 1
    # initial collect at 0
    sim.set_time(0) if False else None
    # We'll iterate
    # Ensure time starts at 0
    if sim.now_ns != 0:
        pass
    # collect initial due samples at 0
    initial_samples = sim.collect()
    for s in initial_samples:
        samples_out.append(s.to_dict())

    # step loop
    steps = int(duration_ms / step_ms) if step_ms > 0 else 0
    for i in range(1, steps + 1):
        t_ms = i * step_ms
        # process events with at_ms <= t_ms
        while ei < ne:
            ev = events[ei]
            ev_t = float(ev.get("at_ms", (ev.get("at_ns", 0) / 1e6) if "at_ns" in ev else 0.0))
            if ev_t <= t_ms:
                # advance time to event time first
                pass
                ei += 1
                # We'll apply after advancing time below; but need time. Apply now with sim time? 
                # Simpler: apply immediately
                sim._apply_event(ev)
                sim._events_log.append({"time_ns": sim.now_ns, "event": ev})
            else:
                break
        new_samples = sim.advance(ms=step_ms)
        for s in new_samples:
            samples_out.append(s.to_dict())

    # final flush
    flushed = sim.advance(ms=int(config.get("final_advance_ms", 0)))
    for s in flushed:
        samples_out.append(s.to_dict())

    trace = {
        "simulated": True,
        "scenario": scenario["id"],
        "name": scenario["name"],
        "seed": seed,
        "duration_ms": duration_ms,
        "step_ms": step_ms,
        "final_time_ns": sim.now_ns,
        "final_time_ms": sim.now_ns / 1_000_000.0,
        "sensors": list(sim.sensors.keys()),
        "samples": samples_out,
        "observations": samples_out,
        "events": sim._events_log,
        "faults": sim._faults,
        "sensor_faults": {k: dict(v) for k, v in sim._sensor_faults.items()},
        "true_state": sim.get_true_state(),
    }
    return trace


def list_scenarios(directory: str | Path) -> List[Path]:
    d = Path(directory)
    if not d.is_dir():
        return []
    out = []
    for p in sorted(d.iterdir()):
        if p.suffix.lower() in (".json", ".yaml", ".yml"):
            out.append(p)
    return out
