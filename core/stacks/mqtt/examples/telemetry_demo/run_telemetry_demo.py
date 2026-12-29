#!/usr/bin/env python3
"""Host-only MQTT 3.1.1 telemetry fixture for BH-IND-003B.

This is a small loopback test fixture, not a production broker. It uses its own
Python MQTT parser (not Bharat C code) to verify the packets encoded by the C
demo, then checks the topic and synthetic telemetry JSON payload. The demo
publishes at QoS 1 and the fixture sends a PUBACK for each PUBLISH; the demo
reports each sample only after its PUBACK is processed.
"""
import json
import os
import socket
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[5]
SRC_DIR = Path(__file__).resolve().parent
BUILD_DIR = Path(os.environ.get("BUILD_DIR", "/tmp/bharat_mqtt_demo"))
BIN = BUILD_DIR / "mqtt_energy_telemetry_demo"
TOPIC = b"bharat/energy/meter01/telemetry"


def build_demo() -> None:
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    cc = os.environ.get("CC", "cc")
    cmd = [
        cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
        f"-I{ROOT / 'core/stacks/include'}",
        str(ROOT / "core/stacks/mqtt/mqtt_codec.c"),
        str(ROOT / "core/stacks/mqtt/mqtt_stream.c"),
        str(ROOT / "core/stacks/mqtt/mqtt_client.c"),
        str(SRC_DIR / "mqtt_energy_telemetry_demo.c"),
        "-o", str(BIN),
    ]
    subprocess.run(cmd, check=True)


class MqttReader:
    """Independent minimal MQTT 3.1.1 byte reader for the fixture."""

    def __init__(self, conn: socket.socket):
        self.conn = conn

    def read_exact(self, n: int) -> bytes:
        data = b""
        while len(data) < n:
            chunk = self.conn.recv(n - len(data))
            if not chunk:
                raise ConnectionError("peer closed before packet completed")
            data += chunk
        return data

    def read_packet(self):
        first = self.read_exact(1)[0]
        ptype = first >> 4
        flags = first & 0x0F
        multiplier = 1
        remaining = 0
        for _ in range(4):
            byte = self.read_exact(1)[0]
            remaining += (byte & 0x7F) * multiplier
            if not (byte & 0x80):
                break
            multiplier *= 128
        else:
            raise ValueError("malformed Remaining Length")
        if remaining > 512:
            raise ValueError("fixture packet limit exceeded")
        body = self.read_exact(remaining) if remaining else b""
        return ptype, flags, body


def parse_connect(flags: int, body: bytes):
    assert flags == 0, "CONNECT flags must be 0"
    assert len(body) >= 12, "short CONNECT"
    proto_len = struct.unpack("!H", body[0:2])[0]
    assert proto_len == 4 and body[2:6] == b"MQTT", "protocol name must be MQTT"
    level = body[6]
    connect_flags = body[7]
    keepalive = struct.unpack("!H", body[8:10])[0]
    assert level == 4, "protocol level must be 4"
    assert connect_flags == 0x02, "only clean session without will/auth is supported"
    client_len = struct.unpack("!H", body[10:12])[0]
    client = body[12:12 + client_len]
    assert len(client) == client_len and 1 <= client_len <= 23
    assert all(chr(c).isalnum() and ord(chr(c)) < 128 for c in client), "client id"
    assert 12 + client_len == len(body), "unexpected trailing CONNECT bytes"
    return client, keepalive


def parse_publish(flags: int, body: bytes):
    qos = (flags >> 1) & 0x03
    dup = bool(flags & 0x08)
    retain = bool(flags & 0x01)
    assert qos == 1, "demo must publish at QoS 1"
    assert not dup, "demo must not set DUP on first transmission"
    assert len(body) >= 4, "short PUBLISH"
    topic_len = struct.unpack("!H", body[0:2])[0]
    assert topic_len > 0 and 4 + topic_len <= len(body)
    topic = body[2:2 + topic_len]
    packet_id = struct.unpack("!H", body[2 + topic_len:4 + topic_len])[0]
    assert packet_id != 0, "packet identifier must be non-zero"
    payload = body[4 + topic_len:]
    return topic, payload, retain, packet_id


def run_fixture(expected_count: int) -> None:
    listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    listener.bind(("127.0.0.1", 0))
    listener.listen(1)
    listener.settimeout(10.0)
    port = listener.getsockname()[1]

    proc = subprocess.Popen(
        [str(BIN), "--port", str(port), "--count", str(expected_count)],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    conn = None
    session_present = 0
    client_id = None
    received = []
    seen_ids = set()
    disconnected = False
    try:
        conn, _ = listener.accept()
        conn.settimeout(10.0)
        reader = MqttReader(conn)
        while True:
            ptype, flags, body = reader.read_packet()
            if ptype == 1:
                client_id, keepalive = parse_connect(flags, body)
                assert keepalive > 0
                conn.sendall(bytes([0x20, 0x02, session_present, 0x00]))
            elif ptype == 3:
                topic, payload, retain, packet_id = parse_publish(flags, body)
                assert topic == TOPIC, f"unexpected topic {topic!r}"
                assert not retain, "demo should not set RETAIN"
                assert packet_id not in seen_ids, f"duplicate packet id {packet_id}"
                seen_ids.add(packet_id)
                record = json.loads(payload.decode("utf-8"))
                assert record.get("simulated") is True, "telemetry must be labelled simulated"
                assert record.get("source") == "synthetic_meter"
                assert record["sample"] == len(received) + 1
                for field in (
                    "voltage_v", "current_a", "active_power_w",
                    "apparent_power_va", "power_factor", "frequency_hz",
                    "temperature_c",
                ):
                    assert field in record, f"missing {field}"
                received.append((topic, payload, packet_id))
                conn.sendall(bytes([
                    0x40, 0x02,
                    (packet_id >> 8) & 0xFF,
                    packet_id & 0xFF,
                ]))
            elif ptype == 12:
                assert flags == 0 and body == b"", "PINGREQ must have no body"
                conn.sendall(bytes([0xD0, 0x00]))
            elif ptype == 14:
                assert flags == 0 and body == b"", "DISCONNECT must have no body"
                disconnected = True
                break
            else:
                raise AssertionError(f"unexpected packet type {ptype}")
        conn.close()
        conn = None
        stdout, stderr = proc.communicate(timeout=5)
        if proc.returncode != 0:
            raise RuntimeError(f"demo exited {proc.returncode}: {stderr.strip()}")
        assert client_id is not None and len(received) == expected_count
        assert disconnected
        assert "simulated" in stdout
        assert stdout.count("DEMO: ACKNOWLEDGED") == expected_count
        print(stdout.strip())
        print(
            f"PASS: host MQTT fixture received and acknowledged {len(received)} QoS 1 "
            f"PUBLISH packets on {TOPIC.decode()} from client {client_id.decode()} "
            f"(synthetic telemetry, packet ids {sorted(seen_ids)})"
        )
    finally:
        if conn is not None:
            try:
                conn.close()
            except OSError:
                pass
        listener.close()
        if proc.poll() is None:
            proc.kill()
            proc.wait(timeout=5)


def main() -> int:
    count = int(sys.argv[1]) if len(sys.argv) > 1 else 3
    if count < 1 or count > 100:
        print("usage: run_telemetry_demo.py [count 1..100]", file=sys.stderr)
        return 2
    build_demo()
    run_fixture(count)
    return 0


if __name__ == "__main__":
    sys.exit(main())
