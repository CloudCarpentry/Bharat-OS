#!/usr/bin/env python3
"""Build a GUI target and prove that QEMU scanout contains a real frame."""

from __future__ import annotations

import argparse
import collections
import json
import re
import socket
import subprocess
import sys
import time
from dataclasses import dataclass
from pathlib import Path
import typing
from typing import BinaryIO

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.build.paths import get_manifest_dir, get_output_root
from tools.build.target_resolver import resolve_yaml_target
from tools.run.runner_qemu import build_qemu_command, load_run_manifest
from tools.test.gui_windows import Desktop, WindowCheckError, check_windows

DEFAULT_TARGET = REPO_ROOT / "delivery/targets/qemu/x86_64_showcase_gui.yaml"
DISPLAY_MARKER = "[gui] display-ready"
FRAME_MARKER = "[gui] first-frame-presented"
HOME_MARKER = "UI_NATIVE: HOME_VISIBLE"
PROGRAMS_MARKER = "[gui] front panel="
INPUT_MARKER = "[gui] input-observed"
SCREEN_MARKER = "[gui] screen="
# The middle of the System tile on Home. Each size has another layout (shell_layout.c)
SYSTEM_TILE = {
    (1024, 768): (272, 252),
    (800, 480): (196, 252),
    (480, 800): (89, 395),
    (1280, 480): (920, 122),
    (240, 240): (120, 156),
    (1920, 1080): (406, 364),
}
ABSOLUTE_MAX = 32767  # the range of QMP for every absolute pointer
MODE_PATTERN = re.compile(r"\[gui\] display-ready width=(\d+) height=(\d+)")
FORBIDDEN_MARKERS = ("PANIC", "ASSERT", "FAULT", "Unhandled exception")


class GuiSmokeError(RuntimeError):
    """A stable, user-facing visual smoke failure."""


class IncrementalLogReader:
    def __init__(self, path: Path):
        self.path = path
        self.file: typing.TextIO | None = None
        self.tail = ""

    def read_new_content(self, overlap: int = 256) -> str:
        if self.file is None:
            if not self.path.exists():
                return ""
            self.file = self.path.open("r", encoding="utf-8", errors="replace")
        new_data = self.file.read()
        if not new_data:
            return self.tail

        content = self.tail + new_data
        self.tail = content[-overlap:] if len(content) > overlap else content
        return content

    def close(self) -> None:
        if self.file:
            self.file.close()
            self.file = None


MAX_IMAGE_DIMENSION = 16384


@dataclass(frozen=True)
class PpmImage:
    width: int
    height: int
    pixels: bytes


def _ppm_token(stream: BinaryIO) -> bytes:
    token = bytearray()
    while True:
        byte = stream.read(1)
        if not byte:
            raise GuiSmokeError("malformed PPM: unexpected end of header")
        if byte == b"#":
            comment = stream.readline(1024)
            if len(comment) == 1024 and not comment.endswith(b"\n"):
                raise GuiSmokeError("malformed PPM: comment too long")
            continue
        if not byte.isspace():
            token.extend(byte)
            break
    while True:
        byte = stream.read(1)
        if not byte or byte.isspace():
            return bytes(token)
        token.extend(byte)
        if len(token) > 128:
            raise GuiSmokeError("malformed PPM: header token too long")


def read_ppm(path: Path) -> PpmImage:
    """Read the binary P6 subset emitted by QEMU's screendump command."""
    try:
        with path.open("rb") as stream:
            magic = _ppm_token(stream)
            width_raw = _ppm_token(stream)
            height_raw = _ppm_token(stream)
            max_value_raw = _ppm_token(stream)
            if magic != b"P6":
                raise GuiSmokeError("malformed PPM: expected P6 magic")
            try:
                width = int(width_raw)
                height = int(height_raw)
                max_value = int(max_value_raw)
            except ValueError as exc:
                raise GuiSmokeError("malformed PPM: non-numeric dimensions") from exc
            if width <= 0 or height <= 0:
                raise GuiSmokeError(f"malformed PPM: zero or negative dimensions")
            if width > MAX_IMAGE_DIMENSION or height > MAX_IMAGE_DIMENSION:
                raise GuiSmokeError(f"malformed PPM: dimensions exceed {MAX_IMAGE_DIMENSION}")
            if max_value != 255:
                raise GuiSmokeError(f"malformed PPM: invalid max value {max_value}")
            expected_size = width * height * 3
            pixels = stream.read(expected_size + 1)
    except OSError as exc:
        raise GuiSmokeError(f"cannot read screenshot: {exc}") from exc
    if len(pixels) < expected_size:
        raise GuiSmokeError(f"malformed PPM: truncated pixel data, expected {expected_size} but got {len(pixels)}")
    if len(pixels) > expected_size:
        raise GuiSmokeError(f"malformed PPM: extra pixel data beyond expected {expected_size} bytes")
    return PpmImage(width, height, pixels)


def validate_frame(
    image: PpmImage,
    expected_width: int,
    expected_height: int,
    *,
    minimum_colors: int = 8,
    minimum_non_dominant_ratio: float = 0.01,
) -> tuple[int, float]:
    """Reject dimensions that disagree with the guest and blank/uniform scanout."""
    if (image.width, image.height) != (expected_width, expected_height):
        raise GuiSmokeError(
            "screenshot dimensions "
            f"{image.width}x{image.height} do not match guest mode "
            f"{expected_width}x{expected_height}"
        )
    it = iter(image.pixels)
    counts = collections.Counter(zip(it, it, it))
    pixel_count = image.width * image.height
    dominant = max(counts.values())
    non_dominant_ratio = (pixel_count - dominant) / pixel_count
    if len(counts) < minimum_colors or non_dominant_ratio < minimum_non_dominant_ratio:
        raise GuiSmokeError(
            "scanout is blank or uniform: "
            f"colors={len(counts)} non_dominant_ratio={non_dominant_ratio:.6f}; "
            f"required colors>={minimum_colors} ratio>={minimum_non_dominant_ratio:.6f}"
        )
    return len(counts), non_dominant_ratio


def validate_frame_change(
    before: PpmImage,
    after: PpmImage,
    *,
    minimum_changed_ratio: float = 0.0001,
    maximum_changed_ratio: float = 0.50,
) -> float:
    """Require a bounded visual response rather than an unchanged or reset frame."""
    if (before.width, before.height) != (after.width, after.height):
        raise GuiSmokeError("interaction screenshots have different dimensions")
    it1 = iter(before.pixels)
    it2 = iter(after.pixels)
    changed = sum(
        p1 != p2
        for p1, p2 in zip(zip(it1, it1, it1), zip(it2, it2, it2))
    )
    ratio = changed / (before.width * before.height)
    if ratio < minimum_changed_ratio:
        raise GuiSmokeError(
            f"input produced no visible change: changed_ratio={ratio:.6f}; "
            f"required>={minimum_changed_ratio:.6f}"
        )
    if ratio > maximum_changed_ratio:
        raise GuiSmokeError(
            f"input changed too much of the frame: changed_ratio={ratio:.6f}; "
            f"required<={maximum_changed_ratio:.6f}"
        )
    return ratio


# A Unix socket path, or a loopback (host, port) where Python has no AF_UNIX.
QmpAddress = Path | tuple[str, int]


def choose_qmp_address(
    artifact_dir: Path, use_unix: bool = hasattr(socket, "AF_UNIX")
) -> QmpAddress:
    """Prefer a private Unix socket; Windows Python only offers loopback TCP."""
    if use_unix:
        return artifact_dir / "qmp.sock"
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()


def qmp_argument(address: QmpAddress) -> str:
    if isinstance(address, tuple):
        return f"tcp:{address[0]}:{address[1]},server=on,wait=off"
    return f"unix:{address},server=on,wait=off"


def make_qemu_command(manifest: dict, serial_log: Path, qmp_address: QmpAddress) -> list[str]:
    """Construct a windowless QEMU command while retaining the emulated display."""
    base = build_qemu_command(manifest, display_override="headless")
    command: list[str] = []
    index = 0
    while index < len(base):
        argument = base[index]
        if argument == "-nographic":
            index += 1
            continue
        if argument in ("-serial", "-display"):
            index += 2
            continue
        command.append(argument)
        index += 1
    command.extend(
        [
            "-display",
            "none",
            "-serial",
            f"file:{serial_log}",
            "-qmp",
            qmp_argument(qmp_address),
        ]
    )
    return command


class QmpClient:
    def __init__(self, address: QmpAddress, deadline: float):
        if isinstance(address, tuple):
            family, target = socket.AF_INET, address
        else:
            family, target = socket.AF_UNIX, str(address)
        while True:
            self._socket = socket.socket(family, socket.SOCK_STREAM)
            self._socket.settimeout(max(0.1, deadline - time.monotonic()))
            try:
                self._socket.connect(target)
                break
            except (FileNotFoundError, ConnectionRefusedError, TimeoutError):
                self._socket.close()
                if time.monotonic() >= deadline:
                    raise GuiSmokeError("timed out connecting to QMP")
                time.sleep(0.05)
        remaining = max(0.1, deadline - time.monotonic())
        self._socket.settimeout(remaining)
        self._stream = self._socket.makefile("rwb", buffering=0)
        greeting = self._read_response()
        if "QMP" not in greeting:
            self.close()
            raise GuiSmokeError("QMP greeting was missing")
        self.execute("qmp_capabilities")

    def _read_response(self) -> dict:
        while True:
            line = self._stream.readline()
            if not line:
                raise GuiSmokeError("QMP connection closed unexpectedly")
            try:
                response = json.loads(line)
            except json.JSONDecodeError as exc:
                raise GuiSmokeError("QMP returned malformed JSON") from exc
            if "event" not in response:
                return response

    def execute(self, name: str, arguments: dict | None = None) -> dict:
        request: dict[str, object] = {"execute": name}
        if arguments:
            request["arguments"] = arguments
        self._stream.write(json.dumps(request).encode("utf-8") + b"\r\n")
        response = self._read_response()
        if "error" in response:
            description = response["error"].get("desc", "unknown QMP error")
            raise GuiSmokeError(f"QMP {name} failed: {description}")
        return response

    def close(self) -> None:
        try:
            self._stream.close()
        finally:
            self._socket.close()


def wait_for_markers(
    serial_log: Path, process: subprocess.Popen, deadline: float
) -> tuple[int, int]:
    observed_display = False
    observed_frame = False
    width = 0
    height = 0
    reader = IncrementalLogReader(serial_log)
    try:
        while time.monotonic() < deadline:
            content = reader.read_new_content()
            if content:
                for forbidden in FORBIDDEN_MARKERS:
                    if forbidden in content:
                        raise GuiSmokeError(
                            f"forbidden serial marker observed: {forbidden}"
                        )
                if not observed_display:
                    match = MODE_PATTERN.search(content)
                    if match:
                        width, height = int(match.group(1)), int(match.group(2))
                        observed_display = True
                if not observed_frame:
                    if FRAME_MARKER in content:
                        observed_frame = True
                if observed_display and observed_frame:
                    return width, height
            return_code = process.poll()
            if return_code is not None:
                raise GuiSmokeError(
                    f"QEMU exited with status {return_code} before the first-frame markers"
                )
            time.sleep(0.05)
        missing = []
        if not observed_display:
            missing.append(DISPLAY_MARKER)
        if not observed_frame:
            missing.append(FRAME_MARKER)
        raise GuiSmokeError(
            f"timed out waiting for serial markers: {', '.join(missing)}"
        )
    finally:
        reader.close()


def wait_for_marker(
    serial_log: Path, process: subprocess.Popen, deadline: float, marker: str
) -> None:
    reader = IncrementalLogReader(serial_log)
    try:
        while time.monotonic() < deadline:
            content = reader.read_new_content()
            if content:
                for forbidden in FORBIDDEN_MARKERS:
                    if forbidden in content:
                        raise GuiSmokeError(
                            f"forbidden serial marker observed: {forbidden}"
                        )
                if marker in content:
                    return
            return_code = process.poll()
            if return_code is not None:
                raise GuiSmokeError(
                    f"QEMU exited with status {return_code} before {marker}"
                )
            time.sleep(0.05)
        raise GuiSmokeError(f"timed out waiting for serial marker: {marker}")
    finally:
        reader.close()


def stop_qemu(process: subprocess.Popen, qmp: QmpClient | None) -> bool:
    """Request a clean QMP shutdown, falling back to bounded termination."""
    forced = False
    if process.poll() is not None:
        return forced
    if qmp is not None:
        try:
            qmp.execute("quit")
        except (GuiSmokeError, OSError):
            # QEMU can exit before its reply arrives, which resets a TCP
            # connection. The wait below decides whether it had to be forced.
            pass
    try:
        process.wait(timeout=3)
    except subprocess.TimeoutExpired:
        forced = True
        process.terminate()
        try:
            process.wait(timeout=2)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=2)
    return forced


def run_checked(command: list[str]) -> None:
    print(f"[gui-smoke] command: {' '.join(command)}", flush=True)
    result = subprocess.run(command, cwd=REPO_ROOT, check=False)
    if result.returncode != 0:
        raise GuiSmokeError(
            f"command failed with status {result.returncode}: {' '.join(command)}"
        )


def capture(qmp: QmpClient, path: Path) -> PpmImage:
    qmp.execute("screendump", {"filename": str(path), "format": "ppm"})
    return read_ppm(path)


def send_key(qmp: QmpClient, name: str, down: bool) -> None:
    key = {"down": down, "key": {"type": "qcode", "data": name}}
    qmp.execute("input-send-event", {"events": [{"type": "key", "data": key}]})


def type_keys(qmp: QmpClient, names: list[str]) -> None:
    """Press and release keys, given as QEMU names, one after the other."""
    for name in names:
        send_key(qmp, name, True)
        send_key(qmp, name, False)


def press_chord(qmp: QmpClient, names: list[str]) -> None:
    """Press all keys, and then release them the other way around."""
    for name in names:
        send_key(qmp, name, True)
    for name in reversed(names):
        send_key(qmp, name, False)


def place_of_display(command: list[str], names: tuple[str, ...]) -> int:
    display = [i for i, argument in enumerate(command) if argument.split(",")[0] in names]
    if len(display) != 1:
        raise GuiSmokeError(f"this needs a target with one {' or '.join(names)}")
    return display[0]


def with_virtio_gpu(command: list[str]) -> list[str]:
    """The same machine and monitor, but the screen is not memory: the guest needs a driver."""
    if "virtio-gpu-pci" in command:
        return [*command, "-vga", "none"]  # a PC, which has it beside its VGA card
    changed = list(command)
    place = place_of_display(command, ("bochs-display",))
    changed[place] = changed[place].replace("bochs-display", "virtio-gpu-pci")
    return changed


def with_display_size(command: list[str], size: tuple[int, int]) -> list[str]:
    """The same machine with a monitor of another size. The kernel reads it from the EDID, and
    the driver of a virtio GPU asks for it."""
    changed = list(command)
    place = place_of_display(command, ("bochs-display", "virtio-gpu-pci"))
    changed[place] = f"{command[place].split(',')[0]},xres={size[0]},yres={size[1]}"
    return changed


def has_tablet(command: list[str]) -> bool:
    """A tablet reports positions, and a mouse only how far it moved."""
    return any(argument.startswith("virtio-tablet") for argument in command)


def has_touch(command: list[str]) -> bool:
    return any(argument.startswith("virtio-multitouch") for argument in command)


def absolute(at: int, size: int) -> int:
    """The guest calculates value * (size - 1) / maximum and rounds down, so this aims at the
    middle between the pixel and the next one."""
    return min(ABSOLUTE_MAX, (2 * at + 1) * ABSOLUTE_MAX // (2 * (size - 1)))


class Pointer:
    """The mouse or tablet of the guest, which starts in the middle of the display."""

    def __init__(self, qmp: QmpClient, width: int, height: int, tablet: bool):
        self.qmp = qmp
        self.width = width
        self.height = height
        self.tablet = tablet
        self.x = width // 2
        self.y = height // 2

    def move(self, x: int, y: int) -> None:
        if self.tablet:
            kind = "abs"
            values = absolute(x, self.width), absolute(y, self.height)
        else:
            kind = "rel"
            values = (x - self.x, y - self.y)
        self.x, self.y = x, y
        events = [
            {"type": kind, "data": {"axis": axis, "value": value}}
            for axis, value in zip(("x", "y"), values)
        ]
        self.qmp.execute("input-send-event", {"events": events})

    def button(self, down: bool, button: str = "left") -> None:
        data = {"down": down, "button": button}
        self.qmp.execute("input-send-event", {"events": [{"type": "btn", "data": data}]})

    def click(self, x: int, y: int, button: str = "left") -> None:
        self.move(x, y)
        self.button(True, button)
        self.button(False, button)

    def wheel(self, notches: int) -> None:
        """Up is positive. For QEMU the wheel is two buttons."""
        for _ in range(abs(notches)):
            self.button(True, "wheel-up" if notches > 0 else "wheel-down")
            self.button(False, "wheel-up" if notches > 0 else "wheel-down")

    def drag(self, start: tuple[int, int], end: tuple[int, int], steps: int = 10) -> None:
        self.move(*start)
        self.button(True)
        for step in range(1, steps + 1):
            self.move(*(a + (b - a) * step // steps for a, b in zip(start, end)))
        self.button(False)


TOUCH_PAUSE = 0.05  # seconds between two pictures of the fingers


class Fingers:
    """The touch screen of the guest."""

    def __init__(self, qmp: QmpClient, width: int, height: int):
        self.qmp = qmp
        self.width = width
        self.height = height

    def send(self, kind: str, places: list[tuple[int, int]]) -> None:
        """One picture of all fingers. kind: begin, update or end."""
        events = []
        for slot, (x, y) in enumerate(places):
            finger = {"slot": slot, "tracking-id": -1 if kind == "end" else slot}
            events.append({"type": kind, "axis": "x", "value": 0, **finger})
            if kind != "end":
                events += [{"type": "data", "axis": axis, "value": value, **finger}
                           for axis, value in (("x", absolute(x, self.width)),
                                               ("y", absolute(y, self.height)))]
        self.qmp.execute("input-send-event",
                         {"events": [{"type": "mtt", "data": event} for event in events]})

    def tap(self, x: int, y: int) -> None:
        self.slide([(x, y)], [(x, y)], 0)

    def slide(self, start: list[tuple[int, int]], end: list[tuple[int, int]],
              steps: int = 10) -> None:
        """Each finger goes from its place in start to the one in end. Not faster than a real
        one: the device has room for 64 events, and QEMU drops what comes on top."""
        self.send("begin", start)
        for step in range(1, steps + 1):
            time.sleep(TOUCH_PAUSE)
            self.send("update", [(x + (to_x - x) * step // steps, y + (to_y - y) * step // steps)
                                 for (x, y), (to_x, to_y) in zip(start, end)])
        time.sleep(TOUCH_PAUSE)
        self.send("end", end)


def capture_change(
    qmp: QmpClient, path: Path, before: PpmImage, deadline: float, **limits: float
) -> tuple[PpmImage, float]:
    """Capture until the picture differs: the guest draws some time after the input."""
    while True:
        image = capture(qmp, path)
        try:
            return image, validate_frame_change(before, image, **limits)
        except GuiSmokeError:
            if time.monotonic() >= deadline:
                raise
        time.sleep(0.2)


def use_windows(
    qmp: QmpClient, pointer: Pointer, fingers: Fingers | None, serial_log: Path,
    process: subprocess.Popen, deadline: float
) -> None:
    folder = serial_log.parent
    try:
        check_windows(Desktop(
            pointer=pointer,
            fingers=fingers,
            type_keys=lambda names: type_keys(qmp, names),
            chord=lambda names: press_chord(qmp, names),
            capture=lambda: capture(qmp, folder / "windows.ppm"),
            wait_for=lambda marker: wait_for_marker(serial_log, process, deadline, marker),
            serial=lambda: serial_log.read_text(encoding="utf-8", errors="replace"),
            keep=lambda name: capture(qmp, folder / f"{name}.ppm"),
            deadline=deadline,
        ))
    except WindowCheckError as exc:
        raise GuiSmokeError(str(exc)) from exc


def run_smoke(args: argparse.Namespace) -> None:
    target_path = args.target.resolve()
    target = resolve_yaml_target(target_path)
    if target.run is None or target.run.backend != "qemu" or target.run.nographic:
        raise GuiSmokeError("GUI-002 requires a graphical QEMU target")

    run_checked(
        [sys.executable, "tools/build.py", "build", "--target-yaml", str(target_path)]
    )
    run_checked(
        [sys.executable, "tools/build.py", "package", "--target-yaml", str(target_path)]
    )

    manifest_path = get_manifest_dir(target, REPO_ROOT) / "run-manifest.json"
    manifest = load_run_manifest(manifest_path)
    artifact_dir = (
        args.artifact_dir or get_output_root(target, REPO_ROOT) / "artifacts/gui-smoke"
    )
    artifact_dir.mkdir(parents=True, exist_ok=True)
    serial_log = artifact_dir / "serial.log"
    qemu_log = artifact_dir / "qemu.log"
    splash = artifact_dir / "splash.ppm"
    screenshot = artifact_dir / "home.ppm"
    after_key = artifact_dir / "after-key.ppm"
    after_click = artifact_dir / "after-click.ppm"
    qmp_address = choose_qmp_address(artifact_dir)
    stale_files = [serial_log, qemu_log, splash, screenshot, after_key, after_click]
    if isinstance(qmp_address, Path):
        stale_files.append(qmp_address)
    for path in stale_files:
        path.unlink(missing_ok=True)

    command = make_qemu_command(manifest, serial_log, qmp_address)
    if args.virtio_gpu:
        command = with_virtio_gpu(command)
    if args.display:
        command = with_display_size(command, tuple(args.display))
    print(f"[gui-smoke] target: {target_path}")
    print(f"[gui-smoke] qemu: {' '.join(command)}", flush=True)
    deadline = time.monotonic() + args.timeout
    process: subprocess.Popen | None = None
    qmp: QmpClient | None = None
    forced = False
    try:
        with qemu_log.open("wb") as diagnostics:
            process = subprocess.Popen(
                command,
                cwd=REPO_ROOT,
                stdin=subprocess.DEVNULL,
                stdout=diagnostics,
                stderr=subprocess.STDOUT,
            )
            qmp = QmpClient(qmp_address, deadline)
            width, height = wait_for_markers(serial_log, process, deadline)
            if args.display and (width, height) != tuple(args.display):
                raise GuiSmokeError(f"the guest shows {width}x{height}, not what the monitor asks for")
            click = args.click or SYSTEM_TILE.get((width, height))
            if args.input and click is None:
                raise GuiSmokeError(f"--input needs --click for a display of {width}x{height}")
            limits = {
                "minimum_colors": args.minimum_colors,
                "minimum_non_dominant_ratio": args.minimum_non_dominant_ratio,
            }
            first = capture(qmp, splash)
            validate_frame(first, width, height, **limits)
            wait_for_marker(serial_log, process, deadline, HOME_MARKER)
            image = capture(qmp, screenshot)
            color_count, ratio = validate_frame(image, width, height, **limits)
            # The screen must follow the program, not only hold its first frame
            changed_ratio = validate_frame_change(first, image, maximum_changed_ratio=1.0)
            if args.input:
                pointer = Pointer(qmp, width, height, has_tablet(command))
                fingers = Fingers(qmp, width, height) if has_touch(command) else None
                if PROGRAMS_MARKER in serial_log.read_text(encoding="utf-8", errors="replace"):
                    use_windows(qmp, pointer, fingers, serial_log, process, deadline)
                    image = capture(qmp, screenshot)
                type_keys(qmp, ["tab"])
                wait_for_marker(serial_log, process, deadline, INPUT_MARKER)
                # A key moves the focus, so only a small part of the picture may change
                focused, changed_ratio = capture_change(
                    qmp, after_key, image, deadline,
                    minimum_changed_ratio=args.minimum_changed_ratio,
                    maximum_changed_ratio=args.maximum_changed_ratio,
                )
                if fingers is not None:
                    fingers.tap(*click)
                else:
                    pointer.click(*click)
                wait_for_marker(serial_log, process, deadline, SCREEN_MARKER)
                opened, _ = capture_change(
                    qmp, after_click, focused, deadline,
                    minimum_changed_ratio=0.02, maximum_changed_ratio=1.0,
                )
                validate_frame(opened, width, height, **limits)
            print(
                f"[gui-smoke] PASS target={target.name} mode={width}x{height} "
                f"colors={color_count} non_dominant_ratio={ratio:.6f} "
                f"changed_ratio={changed_ratio:.6f} input={'PASS' if args.input else 'NOT RUN'} "
                f"home={screenshot} serial={serial_log}"
            )
    finally:
        if process is not None:
            forced = stop_qemu(process, qmp)
        if qmp is not None:
            qmp.close()
        if isinstance(qmp_address, Path):
            qmp_address.unlink(missing_ok=True)
        if forced:
            print(
                "[gui-smoke] warning: QEMU required forced termination", file=sys.stderr
            )


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Build a GUI target, capture QEMU scanout through QMP, and reject uniform frames."
    )
    parser.add_argument(
        "--target",
        type=Path,
        default=DEFAULT_TARGET,
        help=f"target YAML (default: {DEFAULT_TARGET.relative_to(REPO_ROOT)})",
    )
    parser.add_argument(
        "--artifact-dir",
        type=Path,
        help="artifact output directory (default: target build directory)",
    )
    parser.add_argument(
        "--timeout",
        type=float,
        default=60.0,
        help="bounded boot/QMP timeout in seconds (default: 60)",
    )
    parser.add_argument(
        "--input",
        action="store_true",
        help="also press Tab and click, and require a visible answer to each",
    )
    parser.add_argument(
        "--click",
        type=int,
        nargs=2,
        metavar=("X", "Y"),
        help="what --input clicks; it must open a screen (default: the System tile)",
    )
    parser.add_argument(
        "--display",
        type=int,
        nargs=2,
        metavar=("WIDTH", "HEIGHT"),
        help="give the machine a monitor of this size and require the guest to use it",
    )
    parser.add_argument(
        "--virtio-gpu",
        action="store_true",
        help="replace the display of the machine with a virtio GPU",
    )
    parser.add_argument(
        "--minimum-colors",
        type=int,
        default=8,
        help="minimum distinct RGB colors (default: 8)",
    )
    parser.add_argument(
        "--minimum-non-dominant-ratio",
        type=float,
        default=0.01,
        help="minimum pixels differing from the dominant color (default: 0.01)",
    )
    parser.add_argument(
        "--minimum-changed-ratio",
        type=float,
        default=0.0001,
        help="minimum changed pixel fraction after input (default: 0.0001)",
    )
    parser.add_argument(
        "--maximum-changed-ratio",
        type=float,
        default=0.50,
        help="maximum changed pixel fraction after input (default: 0.50)",
    )
    args = parser.parse_args(argv)
    if (
        args.timeout <= 0
        or args.minimum_colors < 2
        or not 0 < args.minimum_non_dominant_ratio <= 1
        or not 0 < args.minimum_changed_ratio <= args.maximum_changed_ratio <= 1
    ):
        parser.error(
            "timeout must be positive, colors >= 2, and ratios must be ordered in (0, 1]"
        )
    return args


def main(argv: list[str] | None = None) -> int:
    try:
        run_smoke(parse_args(argv))
    except (GuiSmokeError, OSError, ValueError) as exc:
        print(f"[gui-smoke] FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
