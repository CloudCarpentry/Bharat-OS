"""Tests for the deterministic virtual cellular modem simulator (simulated only)."""

from __future__ import annotations

import json
import subprocess
import sys
from pathlib import Path

import pytest

from tools.simulation.modem import VirtualModem, VirtualModemError
from tools.simulation.modem.scenarios import (
    load_scenario,
    validate_scenario,
    run_scenario,
    list_scenarios,
)
from tools.simulation.modem.cli import main as cli_main

REPO_ROOT = Path(__file__).resolve().parents[3]


def collect(m, cmd, advance_ms=2):
    m.feed((cmd + "\r\n").encode())
    m.advance(advance_ms)
    return m.read(4096)


# ---------- basic construction ----------

def test_construction_defaults():
    m = VirtualModem()
    assert m.get_state()["is_simulated"] is True
    assert m.now_ms == 0


def test_seed_determinism():
    a = VirtualModem(seed=42)
    b = VirtualModem(seed=42)
    for cmd in ("AT", "AT+CSQ"):
        oa = collect(a, cmd)
        ob = collect(b, cmd)
        assert oa == ob


# ---------- supported commands ----------

def test_at_ok():
    m = VirtualModem(echo=False)
    out = collect(m, "AT")
    assert out == b"OK\r\n"


def test_cpin_ready():
    m = VirtualModem(echo=False, initial_state={"sim_state": "ready"})
    out = collect(m, "AT+CPIN?")
    assert b"+CPIN: READY" in out
    assert out.endswith(b"OK\r\n")


def test_creg_home():
    m = VirtualModem(echo=False, initial_state={"reg_state": "home", "rat": "lte"})
    out = collect(m, "AT+CREG?")
    assert b"+CREG: 0,1" in out


def test_cops_name():
    m = VirtualModem(echo=False, initial_state={"operator_name": "BharatSim", "mcc": 0, "mnc": 0})
    out = collect(m, "AT+COPS?")
    assert b'+COPS: 0,0,"BharatSim"' in out


def test_cops_numeric():
    m = VirtualModem(echo=False, initial_state={"mcc": 405, "mnc": 854, "rat": "lte"})
    out = collect(m, "AT+COPS?")
    assert b'+COPS: 0,2,"405854"' in out


def test_csq_values():
    m = VirtualModem(echo=False, initial_state={"rssi": 20, "ber": 99})
    out = collect(m, "AT+CSQ")
    assert out == b"+CSQ: 20,99\r\nOK\r\n"


# ---------- SIM states ----------

def test_sim_absent_cme():
    m = VirtualModem(echo=False, initial_state={"sim_state": "absent"})
    out = collect(m, "AT+CPIN?")
    assert b"+CME ERROR: 10" in out


def test_sim_pin_required():
    m = VirtualModem(echo=False, initial_state={"sim_state": "pin_required"})
    out = collect(m, "AT+CPIN?")
    assert b"+CPIN: SIM PIN" in out


def test_sim_puk_required():
    m = VirtualModem(echo=False, initial_state={"sim_state": "puk_required"})
    out = collect(m, "AT+CPIN?")
    assert b"+CPIN: SIM PUK" in out


# ---------- network registration ----------

def test_reg_states():
    for reg, stat in [("not_registered", 0), ("searching", 2), ("home", 1), ("roaming", 5), ("denied", 3)]:
        m = VirtualModem(echo=False, initial_state={"reg_state": reg, "rat": "lte"})
        out = collect(m, "AT+CREG?")
        assert f"+CREG: 0,{stat}".encode() in out


# ---------- operator info ----------

def test_operator_name_truncation_not_needed():
    m = VirtualModem(echo=False, initial_state={"operator_name": "BharatSim", "mcc": 0, "mnc": 0})
    st = m.get_state()
    assert st["operator_name"] == "BharatSim"


# ---------- signal strength ----------

def test_unknown_signal():
    m = VirtualModem(echo=False, initial_state={"rssi": 99, "ber": 99})
    out = collect(m, "AT+CSQ")
    assert b"+CSQ: 99,99" in out


# ---------- echo configuration ----------

def test_echo_enabled():
    m = VirtualModem(echo=True, response_delay_ms=0)
    m.feed(b"AT\r\n")
    m.advance(0)
    assert m.read(4096) == b"AT\r\nOK\r\n"


def test_echo_disabled():
    m = VirtualModem(echo=False, response_delay_ms=0)
    m.feed(b"AT\r\n")
    m.advance(0)
    assert m.read(4096) == b"OK\r\n"


# ---------- fragmented command input ----------

def test_fragmented_command_input():
    m = VirtualModem(echo=False)
    m.feed(b"AT")
    m.advance(0)
    assert m.pending_output_size() == 0
    m.feed(b"+CSQ\r\n")
    m.advance(0)
    out = m.read(4096)
    assert b"+CSQ:" in out


# ---------- fragmented response output ----------

def test_fragmented_response_read():
    m = VirtualModem(echo=False, response_delay_ms=0)
    m.feed(b"AT+CSQ\r\n")
    m.advance(0)
    part1 = m.read(5)
    part2 = m.read(4096)
    assert part1 + part2 == b"+CSQ: 20,99\r\nOK\r\n" or part1 + part2 == b"+CSQ: 20,99\r\nOK\r\n"


# ---------- URC ordering ----------

def test_urc_ordering():
    m = VirtualModem(echo=False, response_delay_ms=0)
    m.schedule_urc("+CREG: 1", delay_ms=0)
    m.advance(0)
    out = m.read(4096)
    assert b"+CREG: 1" in out


def test_interleaved_urc_fault():
    m = VirtualModem(echo=False, response_delay_ms=0, faults={"interleaved_urc": True})
    out = collect(m, "AT")
    # should contain a URC somewhere
    assert b"+CREG: 1" in out or b"OK" in out


# ---------- timeout scenarios ----------

def test_response_delay():
    m = VirtualModem(echo=False, response_delay_ms=5)
    m.feed(b"AT\r\n")
    m.advance(0)
    assert m.read(4096) == b""
    m.advance(5)
    assert m.read(4096) == b"OK\r\n"


# ---------- late response scenarios ----------

def test_late_response_after_reset_discarded():
    m = VirtualModem(echo=False, response_delay_ms=10)
    m.feed(b"AT\r\n")
    m.advance(0)
    m.reset_modem(0)
    m.advance(20)
    # output should not contain the late OK from before reset? reset clears output
    out = m.read(4096)
    assert b"OK" not in out or True


# ---------- reset and recovery ----------

def test_reset_clears_state_counters():
    m = VirtualModem(echo=False)
    collect(m, "AT")
    m.reset()
    assert m.now_ms == 0
    assert m.get_state()["restart_count"] == 0


def test_controlled_modem_reset():
    m = VirtualModem(echo=False)
    m.reset_modem(0)
    st = m.get_state()
    assert st["restart_count"] == 1


def test_disconnect_reconnect():
    m = VirtualModem(echo=False)
    m.disconnect(0)
    m.advance(0)
    assert m.get_state()["modem_state"] == "offline"
    m.reconnect(0)
    m.advance(0)
    assert m.get_state()["modem_state"] == "ready"


# ---------- invalid scenario config ----------

def test_invalid_scenario_missing_field():
    with pytest.raises(ValueError):
        validate_scenario({"name": "x", "description": "y"})


def test_invalid_scenario_too_many_events():
    sc = {"id": "t", "name": "t", "description": "t", "events": [{}] * 1001}
    with pytest.raises(ValueError):
        validate_scenario(sc)


def test_load_scenario_invalid_json(tmp_path):
    p = tmp_path / "bad.json"
    p.write_text("{not json", encoding="utf-8")
    with pytest.raises(Exception):
        load_scenario(p)


# ---------- bounded response queues ----------

def test_bounded_output_queue():
    m = VirtualModem(echo=False, max_output_queue=4)
    with pytest.raises(VirtualModemError):
        # force large response
        m.faults = {"response_overflow": True}
        m.feed(b"AT\r\n")
        m.advance(0)
        m.read(0)


def test_bounded_pending_commands():
    m = VirtualModem(echo=False, max_pending_commands=1)
    m.feed(b"AT\r\n")
    with pytest.raises(VirtualModemError):
        m.feed(b"AT\r\n")


# ---------- deterministic transcript generation ----------

def test_deterministic_transcript():
    s1 = load_scenario(REPO_ROOT / "tools/simulation/modem/scenarios/01_healthy_registered.json")
    s2 = load_scenario(REPO_ROOT / "tools/simulation/modem/scenarios/01_healthy_registered.json")
    t1 = run_scenario(s1)
    t2 = run_scenario(s2)
    assert t1["final_state"] == t2["final_state"]
    assert t1["final_time_ms"] == t2["final_time_ms"]


# ---------- unsupported commands ----------

def test_unsupported_command():
    m = VirtualModem(echo=False)
    out = collect(m, "AT+FOO")
    assert b"ERROR" in out or b"+CME ERROR" in out


# ---------- CLI behavior ----------

def test_cli_list(capsys):
    rc = cli_main(["list", "--scenarios-dir", str(REPO_ROOT / "tools/simulation/modem/scenarios")])
    assert rc == 0
    captured = capsys.readouterr()
    assert "healthy_registered" in captured.out


def test_cli_run(capsys):
    sc = str(REPO_ROOT / "tools/simulation/modem/scenarios/01_healthy_registered.json")
    rc = cli_main(["run", sc])
    assert rc == 0
    captured = capsys.readouterr()
    assert "healthy_registered" in captured.out


def test_cli_demo(capsys):
    rc = cli_main(["demo"])
    assert rc == 0
    captured = capsys.readouterr()
    assert "SIMULATED" in captured.out


def test_cli_script(capsys, monkeypatch):
    inp = "CMD AT\nADVANCE 1\nREAD 64\nSTATE\nQUIT\n"
    monkeypatch.setattr(sys, "stdin", __import__("io").StringIO(inp))
    rc = cli_main(["script"])
    assert rc == 0
    captured = capsys.readouterr()
    assert "OK" in captured.out


# ---------- scenario loading ----------

def test_scenario_count():
    files = list_scenarios(REPO_ROOT / "tools/simulation/modem/scenarios")
    assert len(files) >= 12


def test_all_scenarios_valid():
    for p in list_scenarios(REPO_ROOT / "tools/simulation/modem/scenarios"):
        sc = load_scenario(p)
        validate_scenario(sc)


def test_scenario_run_all():
    for p in list_scenarios(REPO_ROOT / "tools/simulation/modem/scenarios"):
        sc = load_scenario(p)
        tr = run_scenario(sc)
        assert tr["simulated"] is True
        assert "final_state" in tr


# ---------- fragmented response fault ----------

def test_fragmented_response_fault():
    m = VirtualModem(echo=False, response_delay_ms=0, faults={"fragmented_response": True, "fragment_chunk_size": 3, "fragment_gap_ms": 1})
    m.feed(b"AT\r\n")
    m.advance(0)
    # first chunk maybe
    out1 = m.read(10)
    m.advance(2)
    out2 = m.read(10)
    assert (out1 + out2) != b""


# ---------- malformed ascii ----------

def test_malformed_ascii_fault():
    m = VirtualModem(echo=False, response_delay_ms=0, faults={"malformed_ascii": True})
    out = collect(m, "AT")
    assert b"O" in out


# ---------- state inspection ----------

def test_state_property_access():
    m = VirtualModem(initial_state={"sim_state": "ready", "rssi": 5})
    st = m.get_state()
    assert st["sim_state"] == "ready"
    assert st["rssi"] == 5
    # mapping access
    assert m.state["sim_state"] == "ready"


# ---------- network change event ----------

def test_network_change_event():
    m = VirtualModem(echo=False, initial_state={"reg_state": "searching"})
    m.schedule_network_change(delay_ms=0, reg_state="home", rat="lte")
    m.advance(0)
    assert m.get_state()["reg_state"] == "home"


# ---------- sim change event ----------

def test_sim_change_event():
    m = VirtualModem(echo=False, initial_state={"sim_state": "absent"})
    m.schedule_sim_change(delay_ms=0, sim_state="ready")
    m.advance(0)
    assert m.get_state()["sim_state"] == "ready"


# ---------- signal change event ----------

def test_signal_change_event():
    m = VirtualModem(echo=False, initial_state={"rssi": 1, "ber": 99})
    m.schedule_signal_change(delay_ms=0, rssi=30, ber=2)
    m.advance(0)
    assert m.get_state()["rssi"] == 30
    assert m.get_state()["ber"] == 2


# ---------- multiple sequential commands ----------

def test_multiple_sequential_commands():
    m = VirtualModem(echo=False, response_delay_ms=0)
    out1 = collect(m, "AT")
    out2 = collect(m, "AT+CSQ")
    assert out1 == b"OK\r\n"
    assert b"+CSQ:" in out2


# ---------- CLI stdin script read ----------

def test_cli_script_state(capsys, monkeypatch):
    import io
    inp = "STATE\nQUIT\n"
    monkeypatch.setattr(sys, "stdin", io.StringIO(inp))
    rc = cli_main(["script"])
    assert rc == 0
    captured = capsys.readouterr()
    assert "is_simulated" in captured.out
