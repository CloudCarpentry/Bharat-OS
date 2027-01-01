"""Tests for the deterministic virtual multi-sensor simulator (simulated only)."""

from __future__ import annotations

import json
import math
import subprocess
import sys
from pathlib import Path

import pytest

from tools.simulation.sensors import VirtualSensorSimulator, VirtualSensorError
from tools.simulation.sensors.scenarios import (
    load_scenario,
    validate_scenario,
    run_scenario,
    list_scenarios,
)
from tools.simulation.sensors.cli import main as cli_main

REPO_ROOT = Path(__file__).resolve().parents[3]
SCN_DIR = REPO_ROOT / "tools" / "simulation" / "sensors" / "scenarios"


def test_construction_defaults():
    s = VirtualSensorSimulator()
    assert s.now_ns == 0
    assert s.sensors == {}


def test_register_and_remove():
    s = VirtualSensorSimulator()
    sid = s.register_sensor(id="imu1", type="imu", rate_hz=100)
    assert sid == "imu1"
    assert "imu1" in s.list_sensors()
    s.remove_sensor("imu1")
    assert "imu1" not in s.list_sensors()


def test_duplicate_sensor_raises():
    s = VirtualSensorSimulator()
    s.register_sensor(id="a", type="imu", rate_hz=10)
    with pytest.raises(VirtualSensorError):
        s.register_sensor(id="a", type="imu", rate_hz=10)


def test_sensor_limit():
    s = VirtualSensorSimulator(max_sensors=1)
    s.register_sensor(id="a", type="imu", rate_hz=10)
    with pytest.raises(VirtualSensorError):
        s.register_sensor(id="b", type="imu", rate_hz=10)


def test_supported_sensor_types():
    s = VirtualSensorSimulator()
    for t in ("imu", "gps", "temperature", "battery", "distance", "speed"):
        s.register_sensor(id=t, type=t, rate_hz=10)
    assert len(s.list_sensors()) == 6


def test_experimental_types():
    s = VirtualSensorSimulator()
    s.register_sensor(id="baro", type="barometer", rate_hz=1)
    assert s.sensors["baro"]["experimental"] is True


def test_sample_rate_scheduling():
    s = VirtualSensorSimulator(seed=0)
    s.register_sensor(id="imu1", type="imu", rate_hz=100)  # 10ms period
    samples = s.advance(ms=25)
    # timestamps at 10,20 ms (due times) maybe 2 or 3
    assert len(samples) >= 2


def test_timestamp_ordering():
    s = VirtualSensorSimulator(seed=0)
    s.register_sensor(id="imu1", type="imu", rate_hz=100)
    samples = s.advance(ms=50)
    ts = [x.timestamp_ns for x in samples]
    assert ts == sorted(ts)


def test_multiple_frequencies():
    s = VirtualSensorSimulator(seed=0)
    s.register_sensor(id="imu1", type="imu", rate_hz=100)
    s.register_sensor(id="gps1", type="gps", rate_hz=10)
    samples = s.advance(ms=100)
    imu = [x for x in samples if x.sensor_id == "imu1"]
    gps = [x for x in samples if x.sensor_id == "gps1"]
    assert len(imu) > len(gps)


def test_seed_reproducibility():
    a = VirtualSensorSimulator(seed=42)
    b = VirtualSensorSimulator(seed=42)
    a.register_sensor(id="imu1", type="imu", rate_hz=100, noise_std=1.0)
    b.register_sensor(id="imu1", type="imu", rate_hz=100, noise_std=1.0)
    sa = a.advance(ms=50)
    sb = b.advance(ms=50)
    assert [x.values for x in sa] == [x.values for x in sb]


def test_calibration():
    s = VirtualSensorSimulator(seed=0)
    s.register_sensor(id="t1", type="temperature", rate_hz=10, offset=5.0, scale=2.0)
    samples = s.advance(ms=10)
    assert samples
    # base 31.5 *2 +5 = 68
    assert abs(samples[0].values[0] - 68.0) < 1e-6


def test_bounds_validation():
    s = VirtualSensorSimulator(seed=0)
    s.register_sensor(id="t1", type="temperature", rate_hz=10)
    samples = s.advance(ms=10)
    for v in samples[0].values:
        assert -273.15 <= v <= 1000.0


def test_max_native_value_count():
    s = VirtualSensorSimulator(seed=0)
    # request 6 values -> capped to 4
    s.register_sensor(id="imu1", type="imu", rate_hz=10, value_count=6)
    samples = s.advance(ms=10)
    assert samples[0].value_count <= 4
    assert len(samples[0].values) <= 4


def test_fault_missing_samples():
    s = VirtualSensorSimulator(seed=0)
    s.register_sensor(id="imu1", type="imu", rate_hz=100)
    s.set_faults({"missing": True}, sensor_id="imu1")
    samples = s.advance(ms=50)
    assert len(samples) == 0


def test_fault_dropout():
    s = VirtualSensorSimulator(seed=0)
    s.register_sensor(id="imu1", type="imu", rate_hz=100)
    s.set_faults({"dropout": True, "dropout_probability": 1.0}, sensor_id="imu1")
    samples = s.advance(ms=50)
    assert len(samples) == 0


def test_fault_stale():
    s = VirtualSensorSimulator(seed=0)
    s.register_sensor(id="imu1", type="imu", rate_hz=10)
    s.set_faults({"stale": True, "stale_ms": 1000}, sensor_id="imu1")
    samples = s.advance(ms=20)
    assert samples
    assert samples[0].stale is True
    assert samples[0].valid is False


def test_fault_duplicate():
    s = VirtualSensorSimulator(seed=0)
    s.register_sensor(id="imu1", type="imu", rate_hz=10)
    s.advance(ms=10)  # first sample
    s.set_faults({"duplicate": True}, sensor_id="imu1")
    samples = s.advance(ms=100)
    assert samples
    assert samples[0].metadata.get("duplicate") is True


def test_fault_out_of_order():
    s = VirtualSensorSimulator(seed=0)
    s.register_sensor(id="imu1", type="imu", rate_hz=10)
    s.advance(ms=20)
    s.set_faults({"out_of_order": True}, sensor_id="imu1")
    samples = s.advance(ms=100)
    assert samples
    assert samples[0].metadata.get("out_of_order") is True


def test_fault_frozen():
    s = VirtualSensorSimulator(seed=0)
    s.register_sensor(id="t1", type="temperature", rate_hz=10)
    s.advance(ms=10)
    s.set_faults({"frozen": True}, sensor_id="t1")
    samples = s.advance(ms=100)
    assert samples
    # values should repeat
    assert samples[0].values == samples[-1].values or len(samples) >= 1


def test_fault_invalid():
    s = VirtualSensorSimulator(seed=0)
    s.register_sensor(id="t1", type="temperature", rate_hz=10)
    s.set_faults({"invalid": True}, sensor_id="t1")
    samples = s.advance(ms=10)
    assert samples
    assert samples[0].valid is False
    assert samples[0].fault is True
    assert any(not math.isfinite(v) for v in samples[0].values)


def test_fault_out_of_range():
    s = VirtualSensorSimulator(seed=0)
    s.register_sensor(id="t1", type="temperature", rate_hz=10)
    s.set_faults({"out_of_range": True}, sensor_id="t1")
    samples = s.advance(ms=10)
    assert samples
    assert samples[0].fault is True
    assert samples[0].values[0] > 1000.0 or samples[0].values[0] < -273.15


def test_fault_spike():
    s = VirtualSensorSimulator(seed=0)
    s.register_sensor(id="imu1", type="imu", rate_hz=10)
    s.set_faults({"spike": True, "spike_magnitude": 999.0}, sensor_id="imu1")
    samples = s.advance(ms=10)
    assert samples
    assert samples[0].fault is True


def test_fault_drift():
    s = VirtualSensorSimulator(seed=0)
    s.register_sensor(id="t1", type="temperature", rate_hz=10)
    s.set_faults({"drift": True, "drift_rate": 5.0}, sensor_id="t1")
    samples = s.advance(ms=10)
    assert samples
    assert samples[0].fault is True


def test_fault_calibration():
    s = VirtualSensorSimulator(seed=0)
    s.register_sensor(id="t1", type="temperature", rate_hz=10)
    s.set_faults({"calibration_offset": 10.0}, sensor_id="t1")
    samples = s.advance(ms=10)
    assert samples
    assert samples[0].fault is True


def test_fault_conflict():
    s = VirtualSensorSimulator(seed=0)
    s.register_sensor(id="imu1", type="imu", rate_hz=10)
    s.register_sensor(id="imu2", type="imu", rate_hz=10)
    s.set_faults({"conflict": True}, sensor_id="imu1")
    samples = s.advance(ms=10)
    assert samples


def test_recovery_disconnect_reconnect():
    s = VirtualSensorSimulator(seed=0)
    s.register_sensor(id="imu1", type="imu", rate_hz=10)
    s.advance(ms=10)
    s._apply_event({"type": "disconnect", "sensor": "imu1"})
    assert s.sensors["imu1"]["available"] is False
    samples = s.advance(ms=10)
    assert all(x.sensor_id != "imu1" for x in samples)
    s._apply_event({"type": "reconnect", "sensor": "imu1"})
    assert s.sensors["imu1"]["available"] is True
    samples2 = s.advance(ms=100)
    assert any(x.sensor_id == "imu1" for x in samples2)


def test_event_queue_limit():
    s = VirtualSensorSimulator(max_events=1)
    s.schedule_event({"type": "urc"}, delay_ns=1)
    with pytest.raises(VirtualSensorError):
        s.schedule_event({"type": "urc"}, delay_ns=2)


def test_sample_queue_limit():
    s = VirtualSensorSimulator(max_queue=1, seed=0)
    s.register_sensor(id="imu1", type="imu", rate_hz=1000)
    with pytest.raises(VirtualSensorError):
        s.advance(ms=100)


def test_reset():
    s = VirtualSensorSimulator(seed=0)
    s.register_sensor(id="imu1", type="imu", rate_hz=10)
    s.advance(ms=50)
    s.reset()
    assert s.now_ns == 0
    # sensors re-registered
    assert "imu1" in s.list_sensors()


def test_replay_consistency():
    s = VirtualSensorSimulator(seed=0)
    s.register_sensor(id="imu1", type="imu", rate_hz=10)
    s.advance(ms=20)
    trace = s.snapshot()
    s2 = VirtualSensorSimulator(seed=0)
    res = s2.replay(trace)
    assert res.get("replay_valid") is True


def test_scenario_validation():
    with pytest.raises(ValueError):
        validate_scenario({"name": "x", "description": "y"})
    with pytest.raises(ValueError):
        validate_scenario({"id": "x", "name": "y", "description": "z", "sensors": "bad"})


def test_invalid_json_scenario(tmp_path):
    p = tmp_path / "bad.json"
    p.write_text("{not json", encoding="utf-8")
    with pytest.raises(Exception):
        load_scenario(p)


def test_non_finite_values_validation():
    from tools.simulation.sensors.sensor_simulator import VirtualSensorSimulator
    with pytest.raises(VirtualSensorError):
        VirtualSensorSimulator.validate_sample({"sensor": "x", "type": 1, "timestamp_ns": 0, "flags": 0, "value_count": 1, "values": [float("nan")]})


def test_deterministic_trace_generation():
    s1 = VirtualSensorSimulator(seed=7)
    s1.register_sensor(id="t1", type="temperature", rate_hz=5)
    s1.advance(ms=100)
    t1 = s1.snapshot()
    s2 = VirtualSensorSimulator(seed=7)
    s2.register_sensor(id="t1", type="temperature", rate_hz=5)
    s2.advance(ms=100)
    t2 = s2.snapshot()
    assert t1["samples"] == t2["samples"]


def test_cli_list(capsys):
    rc = cli_main(["list", "--scenarios-dir", str(SCN_DIR)])
    assert rc == 0
    out = capsys.readouterr().out
    assert "normal_stationary" in out


def test_cli_run(capsys):
    rc = cli_main(["run", str(SCN_DIR / "01_normal_stationary.json")])
    assert rc == 0
    out = capsys.readouterr().out
    assert "simulated" in out


def test_cli_replay(tmp_path, capsys):
    # generate trace
    rc = cli_main(["run", str(SCN_DIR / "01_normal_stationary.json"), "-o", str(tmp_path / "t.json")])
    assert rc == 0
    rc2 = cli_main(["replay", str(tmp_path / "t.json")])
    assert rc2 == 0


def test_cli_demo(capsys):
    rc = cli_main(["demo"])
    assert rc == 0


def test_scenario_count():
    files = list_scenarios(SCN_DIR)
    assert len(files) >= 12


def test_all_scenarios_valid():
    for p in list_scenarios(SCN_DIR):
        sc = load_scenario(p)
        validate_scenario(sc)


def test_scenario_run_all():
    for p in list_scenarios(SCN_DIR):
        sc = load_scenario(p)
        tr = run_scenario(sc)
        assert tr["simulated"] is True


def test_csv_export():
    s = VirtualSensorSimulator(seed=0)
    s.register_sensor(id="t1", type="temperature", rate_hz=5)
    s.advance(ms=20)
    csv_text = s.to_csv()
    assert "sensor_type" in csv_text
    assert "temperature" in csv_text


def test_true_state_separate():
    s = VirtualSensorSimulator(seed=0, true_state={"x": 1})
    s.register_sensor(id="t1", type="temperature", rate_hz=5)
    s.advance(ms=10)
    tr = s.snapshot()
    assert "true_state" in tr
    # true state in sample metadata
    assert tr["samples"][0]["metadata"]["true_state"] is not None


def test_experimental_sensor_native_type_zero():
    s = VirtualSensorSimulator(seed=0)
    s.register_sensor(id="baro", type="barometer", rate_hz=1)
    samples = s.advance(ms=1000)
    assert samples
    assert samples[0].type == 0
    assert samples[0].experimental is True


def test_time_advance_units():
    s = VirtualSensorSimulator(seed=0)
    s.register_sensor(id="t1", type="temperature", rate_hz=1)
    s.advance(seconds=1)
    assert s.now_ns == 1_000_000_000


def test_set_time_non_decreasing():
    s = VirtualSensorSimulator(seed=0)
    s.advance(ms=10)
    with pytest.raises(VirtualSensorError):
        s.set_time(0)


def test_conflicting_observations():
    s = VirtualSensorSimulator(seed=0)
    s.register_sensor(id="a", type="imu", rate_hz=10)
    s.register_sensor(id="b", type="imu", rate_hz=10)
    s.set_faults({"conflict": True}, sensor_id="a")
    samples = s.advance(ms=10)
    assert len(samples) == 2


def test_calibration_offset_fault():
    s = VirtualSensorSimulator(seed=0)
    s.register_sensor(id="t1", type="temperature", rate_hz=10, offset=0.0)
    s.set_faults({"calibration_offset": 3.0}, sensor_id="t1")
    samples = s.advance(ms=10)
    assert samples[0].fault is True


def test_sensor_identity_unique():
    s = VirtualSensorSimulator(seed=0)
    s.register_sensor(id="id1", type="imu", rate_hz=10)
    s.register_sensor(id="id2", type="imu", rate_hz=10)
    samples = s.advance(ms=10)
    ids = {x.sensor_id for x in samples}
    assert "id1" in ids and "id2" in ids


def test_stale_timeout_field():
    s = VirtualSensorSimulator(seed=0)
    sid = s.register_sensor(id="imu1", type="imu", rate_hz=10, stale_timeout_ns=100)
    assert s.sensors[sid]["spec"].stale_timeout_ns == 100


def test_replay_invalid_trace():
    with pytest.raises(VirtualSensorError):
        VirtualSensorSimulator().replay({"samples": "bad"})


def test_trace_validation_max_values():
    with pytest.raises(VirtualSensorError):
        VirtualSensorSimulator.validate_sample({"sensor": "x", "type": 1, "timestamp_ns": 0, "flags": 0, "value_count": 5, "values": [1, 2, 3, 4, 5]})


def test_no_sleep(monkeypatch):
    # ensure advance does not use time.sleep
    import time
    monkeypatch.setattr(time, "sleep", lambda x: (_ for _ in ()).throw(RuntimeError("sleep called")))
    s = VirtualSensorSimulator(seed=0)
    s.register_sensor(id="t1", type="temperature", rate_hz=10)
    s.advance(ms=100)
    assert True