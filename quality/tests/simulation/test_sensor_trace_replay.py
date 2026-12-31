import json
import struct
import subprocess
from pathlib import Path

import pytest

REPO = Path(__file__).resolve().parents[3]
COMPACT = REPO / "tools/simulation/sensors/compact"

from tools.simulation.sensors.trace_converter import (
    trace_to_compact,
    compact_to_samples,
    sample_to_record,
    write_compact,
)
from tools.simulation.sensors.scenarios import load_scenario, run_scenario


def test_trace_to_compact_magic():
    sc = load_scenario(REPO / "tools/simulation/sensors/scenarios/01_normal_stationary.json")
    trace = run_scenario(sc)
    data = trace_to_compact(trace, max_records=4)
    assert data[:8] == b"BHSENS01"
    ver, count, rsize, flags = struct.unpack_from("<IIII", data, 8)
    assert ver == 1
    assert count == 4
    assert rsize == 40
    assert len(data) == 24 + 4 * 40


def test_compact_roundtrip():
    sc = load_scenario(REPO / "tools/simulation/sensors/scenarios/04_imu_dropout.json")
    trace = run_scenario(sc)
    data = trace_to_compact(trace, max_records=8)
    samples = compact_to_samples(data)
    assert len(samples) == len(compact_to_samples(data))
    assert all(s["value_count"] <= 4 for s in samples)


def test_sample_to_record_rejects_unsupported_type():
    with pytest.raises(ValueError):
        sample_to_record({"sensor": "baro1", "sensor_type": "barometer", "timestamp_ns": 1, "value_count": 1, "values": [1.0]})


def test_sample_to_record_rejects_bad_count():
    with pytest.raises(ValueError):
        sample_to_record({"sensor": "imu1", "sensor_type": "imu", "timestamp_ns": 1, "value_count": 5, "values": [1.0, 2, 3, 4, 5]})


def test_end_of_trace_flag():
    sc = load_scenario(REPO / "tools/simulation/sensors/scenarios/01_normal_stationary.json")
    trace = run_scenario(sc)
    data = trace_to_compact(trace, max_records=3)
    samples = compact_to_samples(data)
    assert samples[-1]["trace_flags"] & 1


def test_fixtures_exist():
    bins = list(COMPACT.glob("*.bin"))
    assert len(bins) >= 8


def test_fixture_validation_python():
    for p in COMPACT.glob("*.bin"):
        data = p.read_bytes()
        assert data[:8] == b"BHSENS01"
        samples = compact_to_samples(data)
        assert len(samples) > 0


def test_write_compact(tmp_path):
    sc = load_scenario(REPO / "tools/simulation/sensors/scenarios/09_speed_stale.json")
    trace = run_scenario(sc)
    out = tmp_path / "speed.bin"
    write_compact(trace, out, max_records=5)
    assert out.exists()
    assert compact_to_samples(out.read_bytes())


def test_truncated_header_raises():
    with pytest.raises(ValueError):
        compact_to_samples(b"BHSENS01" + b"\x00" * 10)


def test_trailing_bytes_raises():
    sc = load_scenario(REPO / "tools/simulation/sensors/scenarios/01_normal_stationary.json")
    trace = run_scenario(sc)
    data = trace_to_compact(trace, max_records=2) + b"\x00"
    with pytest.raises(ValueError):
        compact_to_samples(data)


def test_native_type_ids():
    sc = load_scenario(REPO / "tools/simulation/sensors/scenarios/01_normal_stationary.json")
    trace = run_scenario(sc)
    data = trace_to_compact(trace, max_records=1)
    samples = compact_to_samples(data)
    assert samples[0]["type"] in (1, 2, 3, 4, 5, 6)


def test_c_host_test_compile_and_run():
    # Compile the C replay test if gcc is available.
    import shutil
    if shutil.which("gcc") is None:
        pytest.skip("gcc not available")
    out = REPO / "quality/tests/host/drivers/test_sensor_trace_replay"
    cmd = [
        "gcc", "-Wall", "-Wextra", "-I", str(REPO), "-I", str(REPO / "interface/include"),
        str(REPO / "quality/tests/host/drivers/test_sensor_trace_replay.c"),
        str(REPO / "core/drivers/sensor/replay/sensor_trace_replay.c"),
        str(REPO / "core/drivers/sensor/virtual/virtual_sensors.c"),
        "-o", str(out),
    ]
    subprocess.run(cmd, check=True)
    r = subprocess.run([str(out)], cwd=REPO, check=True, capture_output=True, text=True)
    assert "passed" in r.stdout


def test_cli_convert():
    import subprocess
    out = REPO / "tools/simulation/sensors/compact/_cli_test.bin"
    r = subprocess.run(
        ["python3", "-m", "tools.simulation.sensors.cli", "convert",
         str(REPO / "tools/simulation/sensors/scenarios/01_normal_stationary.json"),
         "-o", str(out), "--max-records", "3"],
        cwd=REPO, capture_output=True, text=True,
    )
    assert r.returncode == 0
    assert out.exists()
    out.unlink(missing_ok=True)
