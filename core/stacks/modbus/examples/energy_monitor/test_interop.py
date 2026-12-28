#!/usr/bin/env python3
"""Independent Modbus TCP and RTU interoperability checks for BH-PROTO-001C/D.

Uses only the Python standard library and hand-built MBAP/PDU/RTU-CRC bytes.
It does not import or call Bharat Modbus code for framing/decoding.
1. Independent Python TCP server <- Bharat client + energy monitor CLI.
2. Independent Python TCP client -> Bharat simulated meter server.
3. Independent Python RTU server over a PTY <- Bharat RTU monitor CLI.
4. Independent Python RTU client over a PTY -> Bharat serial meter server.
"""
import json
import os
import pty
import select
import socket
import struct
import subprocess
import sys
import termios
import threading
import time
import tty
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
BUILD_DIR = SCRIPT_DIR / "build"
MONITOR_BIN = BUILD_DIR / "modbus_energy_monitor"
DEMO_BIN = BUILD_DIR / "modbus_energy_demo"
SERIAL_DEMO_BIN = BUILD_DIR / "modbus_serial_demo"


def ensure_built():
    if not MONITOR_BIN.exists() or not DEMO_BIN.exists() or not SERIAL_DEMO_BIN.exists():
        subprocess.run([str(SCRIPT_DIR / "build.sh")], check=True)


def crc16(data):
    crc = 0xFFFF
    for byte in data:
        crc ^= byte
        for _ in range(8):
            if crc & 1:
                crc = (crc >> 1) ^ 0xA001
            else:
                crc >>= 1
    return crc


def rtu_frame(unit, pdu):
    body = bytes([unit]) + pdu
    return body + struct.pack("<H", crc16(body))


def recv_exact(sock, count):
    data = b""
    while len(data) < count:
        chunk = sock.recv(count - len(data))
        if not chunk:
            raise EOFError("unexpected EOF")
        data += chunk
    return data


def read_response(sock):
    header = recv_exact(sock, 6)
    tx, proto, length = struct.unpack(">HHH", header)
    body = recv_exact(sock, length)
    return tx, proto, body[0], body[1:]


def build_request(tx, unit, pdu):
    return struct.pack(">HHH", tx, 0, 1 + len(pdu)) + bytes([unit]) + pdu


def python_server_thread(sock, done):
    regs = [2305, 4200, 948, 98, 5000, 0xFFD3, 1, 777, 968, 0]
    try:
        conn, _ = sock.accept()
        conn.settimeout(5.0)
        with conn:
            while True:
                try:
                    tx, proto, unit, pdu = read_response(conn)
                except EOFError:
                    break
                if proto != 0:
                    raise AssertionError("client sent bad protocol id")
                if pdu[0] == 0x04:
                    payload = bytes([0x04, len(regs) * 2]) + struct.pack(f">{len(regs)}H", *regs)
                    response = struct.pack(">HHH", tx, 0, 1 + len(payload)) + bytes([unit]) + payload
                    conn.sendall(response)
                else:
                    raise AssertionError(f"unexpected function code {pdu[0]}")
    except Exception as exc:  # noqa: BLE001 - report thread failure to main
        done["error"] = exc
    finally:
        done.set()


def test_independent_server_with_bharat_client():
    sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.bind(("127.0.0.1", 0))
    sock.listen(1)
    port = sock.getsockname()[1]
    done = threading.Event()
    result = {}
    thread = threading.Thread(target=python_server_thread, args=(sock, done), daemon=True)
    thread.start()
    try:
        proc = subprocess.run(
            [
                str(MONITOR_BIN),
                "--host", "127.0.0.1",
                "--port", str(port),
                "--count", "2",
                "--interval-ms", "10",
                "--timeout-ms", "1000",
                "--format", "json",
            ],
            capture_output=True,
            text=True,
            timeout=10,
            check=False,
        )
    finally:
        done.wait(timeout=5)
        sock.close()
        thread.join(timeout=5)
    if "error" in result:
        raise result["error"]
    if proc.returncode != 0:
        raise AssertionError(f"monitor failed rc={proc.returncode} stderr={proc.stderr}")
    lines = [ln for ln in proc.stdout.splitlines() if ln.strip()]
    if len(lines) != 2:
        raise AssertionError(f"expected 2 JSON records, got: {proc.stdout}")
    records = [json.loads(ln) for ln in lines]
    for i, rec in enumerate(records, start=1):
        assert rec["valid"] is True and rec["stale"] is False, rec
        assert rec["sequence"] == i, rec
        assert rec["voltage_v"] == 230.5, rec
        assert rec["current_a"] == 4.2, rec
        assert rec["active_power_w"] == 948, rec
        assert rec["apparent_power_va"] == 968, rec
        assert rec["power_factor"] == 0.98, rec
        assert rec["frequency_hz"] == 50.0, rec
        assert rec["temperature_c"] == -4.5, rec
        assert rec["status"] == 1, rec
    print("PASS: interop independent-python-server -> bharat-client (2 valid JSON samples, signed temp -4.5 C)")


def test_independent_client_with_bharat_server():
    proc = subprocess.Popen(
        [str(DEMO_BIN), "serve", "--port", "0", "--max-requests", "3"],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    try:
        line = proc.stdout.readline().strip()
        if not line.startswith("PORT "):
            raise AssertionError(f"server did not report port: {line!r} stderr={proc.stderr.read()}")
        port = int(line.split()[1])
        sock = socket.create_connection(("127.0.0.1", port), timeout=3.0)
        sock.settimeout(3.0)
        with sock:
            # FC 04: read all 10 input registers.
            sock.sendall(build_request(0x4242, 1, struct.pack(">BHH", 0x04, 0, 10)))
            tx, proto, unit, body = read_response(sock)
            assert tx == 0x4242 and proto == 0 and unit == 1, (tx, proto, unit)
            assert body[0] == 0x04 and body[1] == 20, body
            regs = struct.unpack(">10H", body[2:])
            assert regs == (2310, 5000, 1131, 98, 4998, 285, 1, 1234, 1155, 0), regs

            # FC 06: write attempt must be rejected read-only.
            sock.sendall(build_request(0x4243, 1, struct.pack(">BHH", 0x06, 0, 9999)))
            tx, proto, unit, body = read_response(sock)
            assert tx == 0x4243 and proto == 0 and unit == 1
            assert body == bytes([0x86, 0x01]), body

            # FC 03: holding register 0 is unchanged (2300 = 230.0 V rated).
            sock.sendall(build_request(0x4244, 1, struct.pack(">BHH", 0x03, 0, 1)))
            tx, proto, unit, body = read_response(sock)
            assert tx == 0x4244 and proto == 0 and unit == 1
            assert body[0] == 0x03 and body[1] == 2
            assert struct.unpack(">H", body[2:4])[0] == 2300
        proc.wait(timeout=5)
        if proc.returncode != 0:
            raise AssertionError(f"server exited rc={proc.returncode} stderr={proc.stderr.read()}")
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait(timeout=5)
    print("PASS: interop independent-python-client -> bharat-server (FC04 values, FC06 exception 0x01, read-only intact)")


def test_independent_rtu_server_with_bharat_client():
    master_fd, slave_fd = pty.openpty()
    slave_path = os.ttyname(slave_fd)
    tty.setraw(slave_fd)
    regs = [2305, 4200, 948, 98, 5000, 0xFFD3, 1, 777, 968, 0]
    done = threading.Event()
    result = {}

    def server():
        try:
            buf = b""
            served = 0
            deadline = time.monotonic() + 10.0
            while served < 2 and time.monotonic() < deadline:
                ready, _, _ = select.select([master_fd], [], [], 0.5)
                if not ready:
                    continue
                try:
                    chunk = os.read(master_fd, 64)
                except OSError:
                    break
                if not chunk:
                    break
                buf += chunk
                while len(buf) >= 8 and served < 2:
                    req = buf[:8]
                    buf = buf[8:]
                    assert crc16(req[:-2]) == struct.unpack("<H", req[-2:])[0], req
                    unit = req[0]
                    if req[1] != 0x04:
                        raise AssertionError(f"unexpected function code {req[1]}")
                    payload = bytes([0x04, len(regs) * 2]) + struct.pack(
                        f">{len(regs)}H", *regs
                    )
                    os.write(master_fd, rtu_frame(unit, payload))
                    served += 1
            if served < 2:
                raise AssertionError(f"served only {served} RTU requests")
        except Exception as exc:  # noqa: BLE001 - report thread failure to main
            result["error"] = exc
        finally:
            done.set()

    thread = threading.Thread(target=server, daemon=True)
    thread.start()
    try:
        proc = subprocess.run(
            [
                str(MONITOR_BIN),
                "--transport", "rtu",
                "--device", slave_path,
                "--baud", "9600",
                "--parity", "none",
                "--stop-bits", "1",
                "--count", "2",
                "--interval-ms", "10",
                "--timeout-ms", "1000",
                "--format", "json",
            ],
            capture_output=True,
            text=True,
            timeout=15,
            check=False,
        )
    finally:
        done.wait(timeout=5)
        thread.join(timeout=5)
        os.close(master_fd)
        os.close(slave_fd)
    if "error" in result:
        raise result["error"]
    if proc.returncode != 0:
        raise AssertionError(f"RTU monitor failed rc={proc.returncode} stderr={proc.stderr}")
    lines = [ln for ln in proc.stdout.splitlines() if ln.strip()]
    if len(lines) != 2:
        raise AssertionError(f"expected 2 JSON records, got: {proc.stdout}")
    for i, line in enumerate(lines, start=1):
        rec = json.loads(line)
        assert rec["valid"] is True and rec["stale"] is False, rec
        assert rec["sequence"] == i, rec
        assert rec["voltage_v"] == 230.5, rec
        assert rec["current_a"] == 4.2, rec
        assert rec["active_power_w"] == 948, rec
        assert rec["apparent_power_va"] == 968, rec
        assert rec["power_factor"] == 0.98, rec
        assert rec["frequency_hz"] == 50.0, rec
        assert rec["temperature_c"] == -4.5, rec
        assert rec["status"] == 1, rec
    print("PASS: interop independent-python-rtu-server(PTY) -> bharat-rtu-client (2 valid JSON samples, CRC16, signed temp -4.5 C)")


def test_independent_rtu_client_with_bharat_server():
    proc = subprocess.Popen(
        [str(SERIAL_DEMO_BIN), "serve", "--max-requests", "3"],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    fd = -1
    try:
        line = proc.stdout.readline().strip()
        if not line.startswith("SLAVE "):
            raise AssertionError(f"server did not report slave path: {line!r} stderr={proc.stderr.read()}")
        slave_path = line.split()[1]
        fd = os.open(slave_path, os.O_RDWR | os.O_NOCTTY)
        tty.setraw(fd)
        attrs = termios.tcgetattr(fd)
        attrs[4] = attrs[5] = termios.B9600
        termios.tcsetattr(fd, termios.TCSANOW, attrs)

        def read_exact(count, timeout=4.0):
            data = b""
            end = time.monotonic() + timeout
            while len(data) < count:
                remain = end - time.monotonic()
                if remain <= 0:
                    raise TimeoutError(f"short RTU response {data!r}")
                ready, _, _ = select.select([fd], [], [], remain)
                if not ready:
                    raise TimeoutError(f"short RTU response {data!r}")
                chunk = os.read(fd, count - len(data))
                if not chunk:
                    raise EOFError("RTU slave EOF")
                data += chunk
            return data

        # FC 04: read all 10 input registers.
        os.write(fd, rtu_frame(1, struct.pack(">BHH", 0x04, 0, 10)))
        resp = read_exact(25)
        assert crc16(resp[:-2]) == struct.unpack("<H", resp[-2:])[0], resp
        assert resp[0] == 1 and resp[1] == 0x04 and resp[2] == 20, resp
        regs = struct.unpack(">10H", resp[3:23])
        assert regs == (2310, 5000, 1131, 98, 4998, 285, 1, 1234, 1155, 0), regs

        # FC 06: write attempt must be rejected read-only (exception 0x01).
        os.write(fd, rtu_frame(1, struct.pack(">BHH", 0x06, 0, 9999)))
        resp = read_exact(5)
        assert crc16(resp[:-2]) == struct.unpack("<H", resp[-2:])[0], resp
        assert resp[0] == 1 and resp[1] == 0x86 and resp[2] == 0x01, resp

        # FC 03: holding register 0 unchanged (2300 = 230.0 V rated).
        os.write(fd, rtu_frame(1, struct.pack(">BHH", 0x03, 0, 1)))
        resp = read_exact(7)
        assert crc16(resp[:-2]) == struct.unpack("<H", resp[-2:])[0], resp
        assert resp[0] == 1 and resp[1] == 0x03 and resp[2] == 2, resp
        assert struct.unpack(">H", resp[3:5])[0] == 2300, resp
        os.close(fd)
        fd = -1
        proc.wait(timeout=5)
        if proc.returncode != 0:
            raise AssertionError(f"serial server exited rc={proc.returncode} stderr={proc.stderr.read()}")
    finally:
        if fd >= 0:
            os.close(fd)
        if proc.poll() is None:
            proc.kill()
            proc.wait(timeout=5)
    print("PASS: interop independent-python-rtu-client(PTY) -> bharat-server (CRC16 FC04 values, FC06 exception 0x01, read-only intact)")


def main():
    ensure_built()
    test_independent_server_with_bharat_client()
    test_independent_client_with_bharat_server()
    test_independent_rtu_server_with_bharat_client()
    test_independent_rtu_client_with_bharat_server()
    print("PASS: interop suite (independent Python TCP and RTU client/server)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
