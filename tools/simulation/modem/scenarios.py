"""Scenario loading, validation, and runner for the virtual modem simulator."""

from __future__ import annotations

import json
from pathlib import Path
from typing import Any, Dict, List

from .modem_simulator import VirtualModem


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
    for f in REQUIRED_SCENARIO_FIELDS:
        if f not in scenario:
            raise ValueError(f"scenario missing required field: {f}")
    if not isinstance(scenario["id"], str) or not scenario["id"]:
        raise ValueError("scenario id must be non-empty string")
    if not isinstance(scenario["name"], str):
        raise ValueError("scenario name must be string")
    if not isinstance(scenario["description"], str):
        raise ValueError("scenario description must be string")
    # limits
    events = scenario.get("events", [])
    if not isinstance(events, list):
        raise ValueError("events must be a list")
    if len(events) > 1000:
        raise ValueError("too many events (limit 1000)")
    commands = scenario.get("commands", [])
    if not isinstance(commands, list):
        raise ValueError("commands must be a list")
    if len(commands) > 1000:
        raise ValueError("too many commands (limit 1000)")
    faults = scenario.get("faults", {})
    if not isinstance(faults, dict):
        raise ValueError("faults must be an object")
    config = scenario.get("config", {})
    if not isinstance(config, dict):
        raise ValueError("config must be an object")
    initial_state = scenario.get("state", scenario.get("initial_state", {}))
    if not isinstance(initial_state, dict):
        raise ValueError("state must be an object")
    # line length / queue limits in config
    if "max_line_length" in config:
        v = config["max_line_length"]
        if not isinstance(v, int) or v < 1 or v > 10000:
            raise ValueError("invalid max_line_length")
    if "max_output_queue" in config:
        v = config["max_output_queue"]
        if not isinstance(v, int) or v < 1:
            raise ValueError("invalid max_output_queue")
    # event counts already
    # total execution steps limit
    steps = scenario.get("steps", 0)
    if isinstance(steps, int) and steps > 100000:
        raise ValueError("too many execution steps")
    # seed
    if "seed" in scenario and not isinstance(scenario["seed"], int):
        raise ValueError("seed must be int")


def run_scenario(scenario: Dict[str, Any]) -> Dict[str, Any]:
    validate_scenario(scenario)
    config = scenario.get("config", {})
    initial_state = scenario.get("state", scenario.get("initial_state", {}))
    faults = scenario.get("faults", {})
    modem = VirtualModem(
        seed=int(scenario.get("seed", 0)),
        echo=bool(config.get("echo", True)),
        response_delay_ms=int(config.get("response_delay_ms", 0)),
        command_timeout_ms=int(config.get("command_timeout_ms", 1000)),
        resync_quiet_ms=int(config.get("resync_quiet_ms", 10)),
        max_line_length=int(config.get("max_line_length", 127)),
        max_output_queue=int(config.get("max_output_queue", 4096)),
        max_pending_commands=int(config.get("max_pending_commands", 64)),
        faults=dict(faults),
        initial_state=dict(initial_state),
    )

    # schedule events
    for ev in scenario.get("events", []):
        if not isinstance(ev, dict):
            raise ValueError("event must be object")
        at_ms = int(ev.get("at_ms", 0))
        # advance time to at_ms before scheduling? We schedule relative to 0; but commands may be at different times.
        # We'll handle by stepping timeline globally.
        pass

    # We'll process a combined timeline of commands and events sorted by time.
    timeline = []
    for c in scenario.get("commands", []):
        timeline.append(("cmd", int(c.get("at_ms", 0)), c))
    for ev in scenario.get("events", []):
        timeline.append(("ev", int(ev.get("at_ms", 0)), ev))
    timeline.sort(key=lambda x: x[1])

    # execute
    last_time = 0
    transcript_cmds = []
    for kind, t, payload in timeline:
        if t < last_time:
            t = last_time
        modem.set_time(t)
        last_time = t
        if kind == "cmd":
            cmd_str = payload.get("command", payload.get("cmd", ""))
            modem.feed((cmd_str + "\r\n").encode())
            maxr = payload.get("read_bytes")
            read_data = b""
            if maxr is not None:
                delay = int(config.get("response_delay_ms", 0))
                ra = int(payload.get("read_after_ms", delay + 1))
                if ra > 0:
                    modem.advance(ra)
                read_data = modem.read(int(maxr))
            transcript_cmds.append({
                "at_ms": t,
                "command": cmd_str,
                "command_bytes": (cmd_str + "\r\n").encode(),
                "read_bytes": list(read_data) if False else None,
                "response_bytes": read_data,
            })
        else:
            # event
            etype = payload.get("type", "urc")
            if etype == "urc":
                text = payload.get("text", "")
                delay = int(payload.get("delay_ms", 0))
                modem.schedule_urc(text, delay)
            elif etype in ("network_change", "sim_change", "signal_change"):
                delay = int(payload.get("delay_ms", 0))
                meta = dict(payload)
                meta.setdefault("type", etype)
                modem.schedule_event(meta, delay)
            elif etype == "disconnect":
                modem.disconnect(int(payload.get("delay_ms", 0)))
            elif etype == "reconnect":
                modem.reconnect(int(payload.get("delay_ms", 0)))
            elif etype == "reset":
                modem.reset_modem(int(payload.get("delay_ms", 0)))
            # process due
            modem.advance(0)

    # final advance to flush? advance a bit
    modem.advance(int(config.get("final_advance_ms", 0)))
    # read remaining output into transcript? store
    remaining = modem.read(100000)
    transcript = {
        "simulated": True,
        "scenario": scenario["id"],
        "name": scenario["name"],
        "seed": modem.seed,
        "final_time_ms": modem.now_ms,
        "final_state": modem.get_state(),
        "commands": transcript_cmds,
        "events": modem.events_log,
        "faults": modem.faults,
        "remaining_output_bytes": remaining,
    }
    return _jsonable(transcript)


def _jsonable(obj):
    if isinstance(obj, bytes):
        return {"bytes": obj.decode("latin-1"), "hex": obj.hex()}
    if isinstance(obj, dict):
        return {k: _jsonable(v) for k, v in obj.items()}
    if isinstance(obj, (list, tuple)):
        return [_jsonable(x) for x in obj]
    return obj


def list_scenarios(directory: str | Path) -> List[Path]:
    d = Path(directory)
    if not d.is_dir():
        return []
    out = []
    for p in sorted(d.iterdir()):
        if p.suffix.lower() in (".json", ".yaml", ".yml"):
            out.append(p)
    return out
