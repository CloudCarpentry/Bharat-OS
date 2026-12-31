"""Local CLI for the deterministic virtual AT modem simulator.

All output is simulated. No serial hardware or network is used.
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path
from typing import List, Optional

from .modem_simulator import VirtualModem, VirtualModemError
from .scenarios import list_scenarios, load_scenario, run_scenario


DEFAULT_SCENARIOS_DIR = Path(__file__).resolve().parent / "scenarios"


def _print_json(obj) -> None:
    print(json.dumps(obj, indent=2, sort_keys=True))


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
        transcript = run_scenario(scenario)
    except Exception as e:
        print(f"error: {e}", file=sys.stderr)
        return 2
    if args.output:
        Path(args.output).write_text(
            json.dumps(transcript, indent=2, sort_keys=True) + "\n", encoding="utf-8"
        )
    else:
        _print_json(transcript)
    return 0


def cmd_script(args: argparse.Namespace) -> int:
    """Line-based stdin/stdout scripted mode.

    Script commands:
      CMD <text>        send one AT command (appends CRLF)
      FEED <text>       send raw text without CRLF
      FEEDHEX <hex>     send raw bytes from hex
      ADVANCE <ms>      advance virtual time
      READ [n]          read up to n response bytes (default 4096)
      STATE             print simulator state JSON
      RESET             reset simulation
      FAULT <json>      set fault configuration JSON (or 'clear')
      SCENARIO <path>   load state/seed/faults from scenario file
      QUIT              exit
    """
    modem = VirtualModem(seed=args.seed, echo=not args.no_echo)
    if args.scenario:
        sc = load_scenario(args.scenario)
        cfg = sc.get("config", {})
        modem = VirtualModem(
            seed=int(sc.get("seed", args.seed)),
            echo=bool(cfg.get("echo", not args.no_echo)),
            response_delay_ms=int(cfg.get("response_delay_ms", 0)),
            command_timeout_ms=int(cfg.get("command_timeout_ms", 1000)),
            resync_quiet_ms=int(cfg.get("resync_quiet_ms", 10)),
            faults=dict(sc.get("faults", {})),
            initial_state=dict(sc.get("state", sc.get("initial_state", {}))),
        )
    for line in sys.stdin:
        line = line.rstrip("\r\n")
        if not line.strip():
            continue
        parts = line.split(" ", 1)
        op = parts[0].upper()
        arg = parts[1] if len(parts) > 1 else ""
        try:
            if op == "QUIT":
                break
            elif op == "CMD":
                modem.feed((arg + "\r\n").encode("ascii"))
            elif op == "FEED":
                modem.feed(arg.encode("ascii"))
            elif op == "FEEDHEX":
                modem.feed(bytes.fromhex(arg))
            elif op == "ADVANCE":
                modem.advance(int(arg))
            elif op == "READ":
                n = int(arg) if arg else 4096
                data = modem.read(n)
                _print_json({"bytes": data.decode("latin-1"), "hex": data.hex()})
            elif op == "STATE":
                _print_json(modem.get_state())
            elif op == "RESET":
                modem.reset()
            elif op == "FAULT":
                if arg.strip() == "clear":
                    modem.clear_faults()
                else:
                    modem.set_faults(json.loads(arg))
            elif op == "SCENARIO":
                sc = load_scenario(arg)
                cfg = sc.get("config", {})
                modem = VirtualModem(
                    seed=int(sc.get("seed", 0)),
                    echo=bool(cfg.get("echo", True)),
                    response_delay_ms=int(cfg.get("response_delay_ms", 0)),
                    command_timeout_ms=int(cfg.get("command_timeout_ms", 1000)),
                    resync_quiet_ms=int(cfg.get("resync_quiet_ms", 10)),
                    faults=dict(sc.get("faults", {})),
                    initial_state=dict(sc.get("state", sc.get("initial_state", {}))),
                )
            else:
                print(f"unknown command: {op}", file=sys.stderr)
                return 2
        except (VirtualModemError, ValueError) as e:
            print(f"error: {e}", file=sys.stderr)
            return 2
    return 0


def cmd_demo(args: argparse.Namespace) -> int:
    """Run a short deterministic demo on an ordinary host."""
    modem = VirtualModem(seed=0, echo=True)
    print("SIMULATED virtual modem demo (not a physical modem)")
    for cmd in ("AT", "AT+CPIN?", "AT+CREG?", "AT+COPS?", "AT+CSQ"):
        modem.feed((cmd + "\r\n").encode())
        modem.advance(0)
        data = modem.read(4096)
        print(f">>> {cmd}")
        print(data.decode("ascii", errors="replace").rstrip("\r\n"))
    return 0


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(prog="virtual-modem", description="Deterministic virtual AT modem simulator (simulated only)")
    sub = p.add_subparsers(dest="command")

    pl = sub.add_parser("list", help="list scenario files")
    pl.add_argument("--scenarios-dir", default=str(DEFAULT_SCENARIOS_DIR))
    pl.set_defaults(func=cmd_list)

    pr = sub.add_parser("run", help="run one scenario and print a transcript")
    pr.add_argument("scenario")
    pr.add_argument("--output", "-o", default=None)
    pr.set_defaults(func=cmd_run)

    ps = sub.add_parser("script", help="line-based stdin/stdout scripted mode")
    ps.add_argument("--seed", type=int, default=0)
    ps.add_argument("--no-echo", action="store_true")
    ps.add_argument("--scenario", default=None)
    ps.set_defaults(func=cmd_script)

    pd = sub.add_parser("demo", help="run a short simulated demo")
    pd.set_defaults(func=cmd_demo)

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
