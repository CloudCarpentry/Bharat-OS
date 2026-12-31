"""Local CLI for the deterministic virtual sensor simulator."""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path
from typing import List, Optional

from .sensor_simulator import VirtualSensorSimulator, VirtualSensorError
from .scenarios import list_scenarios, load_scenario, run_scenario

DEFAULT_SCENARIOS_DIR = Path(__file__).resolve().parent / "scenarios"
DEFAULT_FIXTURES_DIR = Path(__file__).resolve().parent / "fixtures"


def _print_json(obj) -> None:
    print(json.dumps(obj, indent=2, sort_keys=True, allow_nan=True))


def cmd_list(args: argparse.Namespace) -> int:
    directory = Path(args.scenarios_dir)
    files = list_scenarios(directory)
    for p in files:
        try:
            sc = load_scenario(p)
            print(f"{sc['id']}: {sc['name']} ({p.name})")
        except Exception as e:
            print(f"{p.name}: INVALID ({e})", file=sys.stderr)
    return 0


def cmd_run(args: argparse.Namespace) -> int:
    try:
        scenario = load_scenario(args.scenario)
        trace = run_scenario(scenario)
    except Exception as e:
        print(f"error: {e}", file=sys.stderr)
        return 2
    # optional csv
    if getattr(args, "csv", False) or (args.output and str(args.output).lower().endswith(".csv")):
        from .sensor_simulator import VirtualSensorSimulator
        sim = VirtualSensorSimulator(seed=trace.get("seed", 0))
        csv_text = sim.to_csv(trace)
        if args.output:
            Path(args.output).write_text(csv_text, encoding="utf-8")
        else:
            print(csv_text, end="")
        return 0
    if args.output:
        Path(args.output).write_text(json.dumps(trace, indent=2, sort_keys=True, allow_nan=True) + "\n", encoding="utf-8")
    else:
        _print_json(trace)
    return 0


def cmd_replay(args: argparse.Namespace) -> int:
    path = Path(args.trace)
    try:
        text = path.read_text(encoding="utf-8")
        trace = json.loads(text)
    except Exception as e:
        print(f"error: {e}", file=sys.stderr)
        return 2
    try:
        from .sensor_simulator import VirtualSensorSimulator
        sim = VirtualSensorSimulator(seed=trace.get("seed", 0))
        result = sim.replay(trace)
    except Exception as e:
        print(f"invalid trace: {e}", file=sys.stderr)
        return 2
    if args.output:
        Path(args.output).write_text(json.dumps(result, indent=2, sort_keys=True, allow_nan=True) + "\n", encoding="utf-8")
    else:
        print(f"replay OK: {len(result.get('samples', []))} samples")
        if getattr(args, "verbose", False):
            _print_json(result)
    return 0


def cmd_demo(args: argparse.Namespace) -> int:
    # one demo: normal measurements, inject fault, restore
    sim = VirtualSensorSimulator(seed=0)
    sim.register_sensor(id="imu", type="imu", rate_hz=50)
    sim.register_sensor(id="gps", type="gps", rate_hz=10)
    sim.register_sensor(id="temp", type="temperature", rate_hz=1)
    sim.register_sensor(id="battery", type="battery", rate_hz=1)
    sim.register_sensor(id="distance", type="distance", rate_hz=20)
    sim.register_sensor(id="speed", type="speed", rate_hz=20)
    print("SIMULATED virtual sensor demo (not physical sensors)")
    samples = sim.advance(ms=100)
    print(f"normal samples: {len(samples)}")
    for s in samples[:5]:
        print(s.to_dict())
    # inject fault
    sim.set_faults({"spike": True, "spike_magnitude": 500.0}, sensor_id="imu")
    fs = sim.advance(ms=100)
    print(f"faulty samples: {len(fs)}")
    for s in fs:
        if s.sensor_id == "imu":
            print("IMU fault sample:", s.to_dict())
    # restore
    sim.clear_faults()
    rs = sim.advance(ms=100)
    print(f"restored healthy samples: {len(rs)}")
    return 0


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(prog="virtual-sensors", description="Deterministic virtual sensor simulator (simulated only)")
    sub = p.add_subparsers(dest="command")
    pl = sub.add_parser("list", help="list scenario files")
    pl.add_argument("--scenarios-dir", default=str(DEFAULT_SCENARIOS_DIR))
    pl.set_defaults(func=cmd_list)

    pr = sub.add_parser("run", help="run one scenario and print a trace")
    pr.add_argument("scenario")
    pr.add_argument("--output", "-o", default=None)
    pr.add_argument("--csv", action="store_true")
    pr.set_defaults(func=cmd_run)

    prr = sub.add_parser("replay", help="replay and validate a trace")
    prr.add_argument("trace")
    prr.add_argument("--output", "-o", default=None)
    prr.add_argument("--verbose", "-v", action="store_true")
    prr.set_defaults(func=cmd_replay)

    pd = sub.add_parser("demo", help="run a short simulated demo")
    pd.set_defaults(func=cmd_demo)

    # allow `python -m tools.simulation.sensors.cli` with no subcommand -> help
    return p


def main(argv: Optional[List[str]] = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    if not getattr(args, "func", None):
        parser.print_help()
        return 1
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
