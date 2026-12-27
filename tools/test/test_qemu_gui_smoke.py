import json
import socket
import subprocess
import tempfile
import threading
import time
import unittest
from pathlib import Path
from unittest import mock

from tools.test.qemu_gui_smoke import (
    GuiSmokeError,
    IncrementalLogReader,
    PpmImage,
    QmpClient,
    Fingers,
    Pointer,
    choose_qmp_address,
    has_tablet,
    with_display_size,
    with_virtio_gpu,
    press_chord,
    make_qemu_command,
    read_ppm,
    stop_qemu,
    validate_frame,
    validate_frame_change,
    INPUT_MARKER,
    wait_for_marker,
    wait_for_markers,
)


class PpmTests(unittest.TestCase):
    def test_reads_commented_ppm(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "frame.ppm"
            path.write_bytes(b"P6\n# qemu\n2 1\n255\n" + bytes((0, 1, 2, 3, 4, 5)))
            image = read_ppm(path)
        self.assertEqual((image.width, image.height), (2, 1))
        self.assertEqual(image.pixels, bytes((0, 1, 2, 3, 4, 5)))

    def test_rejects_malformed_ppm(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "frame.ppm"
            path.write_bytes(b"P3\n1 1\n255\n0 0 0")
            with self.assertRaisesRegex(GuiSmokeError, "expected P6"):
                read_ppm(path)

    def test_rejects_zero_or_negative_dimensions(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "frame.ppm"
            path.write_bytes(b"P6\n-1 1\n255\n" + bytes((0, 1, 2)))
            with self.assertRaisesRegex(GuiSmokeError, "zero or negative"):
                read_ppm(path)
            path.write_bytes(b"P6\n1 0\n255\n" + bytes((0, 1, 2)))
            with self.assertRaisesRegex(GuiSmokeError, "zero or negative"):
                read_ppm(path)

    def test_rejects_excessively_large_dimensions(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "frame.ppm"
            path.write_bytes(b"P6\n16385 1\n255\n" + bytes((0, 1, 2)))
            with self.assertRaisesRegex(GuiSmokeError, "dimensions exceed"):
                read_ppm(path)

    def test_rejects_incorrect_max_color_value(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "frame.ppm"
            path.write_bytes(b"P6\n1 1\n254\n" + bytes((0, 1, 2)))
            with self.assertRaisesRegex(GuiSmokeError, "invalid max value"):
                read_ppm(path)

    def test_rejects_truncated_pixel_data(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "frame.ppm"
            path.write_bytes(b"P6\n1 1\n255\n" + bytes((0, 1)))
            with self.assertRaisesRegex(GuiSmokeError, "truncated pixel data"):
                read_ppm(path)

    def test_rejects_extra_pixel_data(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "frame.ppm"
            path.write_bytes(b"P6\n1 1\n255\n" + bytes((0, 1, 2, 3)))
            with self.assertRaisesRegex(GuiSmokeError, "extra pixel data"):
                read_ppm(path)

    def test_rejects_malformed_header_unexpected_eof(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "frame.ppm"
            path.write_bytes(b"P6\n1 1")
            with self.assertRaisesRegex(GuiSmokeError, "unexpected end of header"):
                read_ppm(path)

    def test_rejects_header_token_too_long(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "frame.ppm"
            path.write_bytes(b"P6\n" + b"1" * 129 + b"\n1\n255\n" + bytes((0, 1, 2)))
            with self.assertRaisesRegex(GuiSmokeError, "header token too long"):
                read_ppm(path)

    def test_rejects_header_comment_too_long(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "frame.ppm"
            path.write_bytes(b"P6\n#" + b"a" * 1024 + b"\n1 1\n255\n" + bytes((0, 1, 2)))
            with self.assertRaisesRegex(GuiSmokeError, "comment too long"):
                read_ppm(path)

    def test_rejects_wrong_dimensions(self):
        image = PpmImage(2, 2, bytes(12))
        with self.assertRaisesRegex(GuiSmokeError, "do not match guest mode"):
            validate_frame(image, 3, 2)

    def test_rejects_uniform_frame(self):
        image = PpmImage(10, 10, bytes((12, 34, 56)) * 100)
        with self.assertRaisesRegex(GuiSmokeError, "blank or uniform"):
            validate_frame(image, 10, 10)

    def test_accepts_diverse_frame(self):
        pixels = b"".join(bytes((index, index, index)) for index in range(100))
        colors, ratio = validate_frame(PpmImage(10, 10, pixels), 10, 10)
        self.assertEqual(colors, 100)
        self.assertGreater(ratio, 0.9)

    def test_rejects_unchanged_interaction_frame(self):
        image = PpmImage(10, 10, bytes((12, 34, 56)) * 100)
        with self.assertRaisesRegex(GuiSmokeError, "no visible change"):
            validate_frame_change(image, image)

    def test_accepts_bounded_interaction_change(self):
        before = PpmImage(10, 10, bytes(300))
        after = PpmImage(10, 10, bytes((255, 0, 0)) + bytes(297))
        self.assertEqual(
            validate_frame_change(before, after, minimum_changed_ratio=0.01),
            0.01,
        )

    def test_rejects_whole_frame_interaction_change(self):
        before = PpmImage(10, 10, bytes(300))
        after = PpmImage(10, 10, bytes((255, 255, 255)) * 100)
        with self.assertRaisesRegex(GuiSmokeError, "too much"):
            validate_frame_change(before, after)


class QmpClientTests(unittest.TestCase):
    def setUp(self):
        self.temp_dir = tempfile.TemporaryDirectory()
        self.sock_path = self.make_address()
        self.server_thread = None
        self.server_socket = None

    def make_address(self):
        return choose_qmp_address(Path(self.temp_dir.name))

    def tearDown(self):
        if self.server_socket:
            self.server_socket.close()
        if self.server_thread:
            self.server_thread.join(timeout=2.0)
        self.temp_dir.cleanup()

    def _run_server(self, handler):
        if isinstance(self.sock_path, tuple):
            self.server_socket = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            self.server_socket.bind(self.sock_path)
        else:
            self.server_socket = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            self.server_socket.bind(str(self.sock_path))
        self.server_socket.listen(1)
        self.server_socket.settimeout(2.0)

        def serve():
            try:
                conn, _ = self.server_socket.accept()
                with conn, conn.makefile("rwb", buffering=0) as stream:
                    handler(stream)
            except Exception:
                pass

        self.server_thread = threading.Thread(target=serve)
        self.server_thread.start()

    def test_valid_greeting_and_capability_negotiation(self):
        def handler(stream):
            stream.write(b'{"QMP": {"version": {"qemu": {"micro": 0, "minor": 0, "major": 6}, "package": ""}, "capabilities": []}}\r\n')
            req = json.loads(stream.readline())
            if req.get("execute") == "qmp_capabilities":
                stream.write(b'{"return": {}}\r\n')

        self._run_server(handler)
        qmp = QmpClient(self.sock_path, time.monotonic() + 1.0)
        qmp.close()

    def test_missing_greeting(self):
        def handler(stream):
            stream.write(b'{"return": {}}\r\n')

        self._run_server(handler)
        with self.assertRaisesRegex(GuiSmokeError, "greeting was missing"):
            QmpClient(self.sock_path, time.monotonic() + 1.0)

    def test_malformed_json(self):
        def handler(stream):
            stream.write(b'{"QMP": ... invalid json ... \r\n')

        self._run_server(handler)
        with self.assertRaisesRegex(GuiSmokeError, "malformed JSON"):
            QmpClient(self.sock_path, time.monotonic() + 1.0)

    def test_asynchronous_event_before_command_response(self):
        def handler(stream):
            stream.write(b'{"QMP": {}}\r\n')
            req = json.loads(stream.readline())
            if req.get("execute") == "qmp_capabilities":
                stream.write(b'{"event": "SOME_EVENT"}\r\n')
                stream.write(b'{"return": {}}\r\n')
            req2 = json.loads(stream.readline())
            if req2.get("execute") == "test_cmd":
                stream.write(b'{"event": "ANOTHER_EVENT"}\r\n')
                stream.write(b'{"return": {"success": true}}\r\n')

        self._run_server(handler)
        qmp = QmpClient(self.sock_path, time.monotonic() + 1.0)
        res = qmp.execute("test_cmd")
        self.assertEqual(res, {"return": {"success": True}})
        qmp.close()

    def test_command_level_error_response(self):
        def handler(stream):
            stream.write(b'{"QMP": {}}\r\n')
            req = json.loads(stream.readline())
            if req.get("execute") == "qmp_capabilities":
                stream.write(b'{"return": {}}\r\n')
            req2 = json.loads(stream.readline())
            if req2.get("execute") == "bad_cmd":
                stream.write(b'{"error": {"class": "GenericError", "desc": "command not found"}}\r\n')

        self._run_server(handler)
        qmp = QmpClient(self.sock_path, time.monotonic() + 1.0)
        with self.assertRaisesRegex(GuiSmokeError, "QMP bad_cmd failed: command not found"):
            qmp.execute("bad_cmd")
        qmp.close()

    def test_connection_closed_during_request(self):
        def handler(stream):
            stream.write(b'{"QMP": {}}\r\n')
            req = json.loads(stream.readline())
            if req.get("execute") == "qmp_capabilities":
                stream.write(b'{"return": {}}\r\n')
            # The client issues next request, server closes stream
            req2 = json.loads(stream.readline())
            # implicitly close when handler ends

        self._run_server(handler)
        qmp = QmpClient(self.sock_path, time.monotonic() + 1.0)
        with self.assertRaisesRegex(GuiSmokeError, "closed unexpectedly"):
            qmp.execute("some_cmd")
        qmp.close()

    def test_connection_timeout(self):
        with self.assertRaisesRegex(GuiSmokeError, "timed out connecting to QMP"):
            QmpClient(self.sock_path, time.monotonic() + 0.1)

    def test_correct_socket_and_stream_cleanup(self):
        def handler(stream):
            stream.write(b'{"wrong": "greeting"}\r\n')

        self._run_server(handler)

        # Test that raising missing greeting cleans up sockets
        original_socket = socket.socket
        created_socket = None

        def mock_socket(*args, **kwargs):
            nonlocal created_socket
            created_socket = original_socket(*args, **kwargs)
            return created_socket

        with mock.patch("socket.socket", side_effect=mock_socket):
            with self.assertRaisesRegex(GuiSmokeError, "greeting was missing"):
                QmpClient(self.sock_path, time.monotonic() + 1.0)

        # If QmpClient cleans up correctly, the socket should be closed
        self.assertTrue(created_socket.fileno() == -1)


class QmpClientTcpTests(QmpClientTests):
    """The same protocol tests over the loopback TCP address used on Windows."""

    def make_address(self):
        address = choose_qmp_address(Path(self.temp_dir.name), use_unix=False)
        self.assertEqual(address[0], "127.0.0.1")
        return address


class HarnessTests(unittest.TestCase):
    @mock.patch("tools.test.qemu_gui_smoke.build_qemu_command")
    def test_command_keeps_display_device_and_adds_private_channels(self, build_command):
        build_command.return_value = [
            "qemu-system-x86_64",
            "-device",
            "virtio-gpu-pci",
            "-nographic",
            "-serial",
            "stdio",
        ]
        command = make_qemu_command({}, Path("serial.log"), Path("qmp.sock"))
        self.assertIn("virtio-gpu-pci", command)
        self.assertNotIn("-nographic", command)
        self.assertIn("file:serial.log", command)
        self.assertIn("unix:qmp.sock,server=on,wait=off", command)

        command = make_qemu_command({}, Path("serial.log"), ("127.0.0.1", 4444))
        self.assertIn("tcp:127.0.0.1:4444,server=on,wait=off", command)

    def test_a_monitor_of_another_size(self):
        command = ["qemu", "-device", "bochs-display,xres=800,yres=480", "-device", "virtio-tablet-pci"]
        self.assertEqual(
            with_display_size(command, (240, 240)),
            ["qemu", "-device", "bochs-display,xres=240,yres=240", "-device", "virtio-tablet-pci"],
        )
        self.assertIn("bochs-display,xres=800,yres=480", command)
        with self.assertRaisesRegex(GuiSmokeError, "bochs-display"):
            with_display_size(["qemu", "-vga", "std"], (240, 240))

    def test_the_display_can_be_a_virtio_gpu(self):
        panel = ["qemu", "-device", "bochs-display,xres=800,yres=480", "-device", "virtio-tablet-pci"]
        self.assertEqual(with_virtio_gpu(panel)[2], "virtio-gpu-pci,xres=800,yres=480")
        self.assertEqual(
            with_display_size(with_virtio_gpu(panel), (240, 240))[2], "virtio-gpu-pci,xres=240,yres=240"
        )
        computer = ["qemu", "-device", "virtio-gpu-pci"]
        self.assertEqual(with_virtio_gpu(computer), [*computer, "-vga", "none"])
        with self.assertRaisesRegex(GuiSmokeError, "bochs-display"):
            with_virtio_gpu(["qemu", "-vga", "std"])

    def test_marker_timeout_is_bounded(self):
        process = mock.Mock()
        process.poll.return_value = None
        with tempfile.TemporaryDirectory() as directory:
            log = Path(directory) / "serial.log"
            with self.assertRaisesRegex(GuiSmokeError, "timed out"):
                wait_for_markers(log, process, 0.0)

    def test_marker_parser_returns_queried_mode(self):
        process = mock.Mock()
        process.poll.return_value = None
        with tempfile.TemporaryDirectory() as directory:
            log = Path(directory) / "serial.log"
            log.write_text(
                "[gui] display-ready width=1024 height=768 refresh=60\n"
                "[gui] first-frame-presented frame=1\n"
            )
            self.assertEqual(wait_for_markers(log, process, 1e20), (1024, 768))

    def test_click_hits_the_pixel_for_both_kinds_of_pointer(self):
        class Recorder:
            def __init__(self):
                self.events = []

            def execute(self, name, arguments):
                self.events += [event["data"] for event in arguments["events"]]

        qmp = Recorder()
        Pointer(qmp, 1024, 768, tablet=True).click(272, 252)
        x, y, press, release = qmp.events
        self.assertEqual((x["axis"], y["axis"]), ("x", "y"))
        self.assertEqual((press["down"], release["down"]), (True, False))
        qmp = Recorder()
        mouse = Pointer(qmp, 1024, 768, tablet=False)
        mouse.click(272, 252)
        self.assertEqual([event["value"] for event in qmp.events[:2]], [272 - 512, 252 - 384])
        # A mouse only says how far it moved since the last time
        qmp.events.clear()
        mouse.drag((280, 250), (180, 350))
        moves = [event["value"] for event in qmp.events if "value" in event]
        self.assertEqual((moves[0], moves[1]), (8, -2))
        self.assertEqual((sum(moves[2::2]), sum(moves[3::2])), (-100, 100))
        self.assertEqual([event["down"] for event in qmp.events if "down" in event], [True, False])
        self.assertTrue(has_tablet(["qemu", "-device", "virtio-tablet-pci"]))
        self.assertFalse(has_tablet(["qemu", "-device", "virtio-mouse-pci"]))

    def test_tablet_reaches_every_pixel(self):
        def pixel(value: int, size: int) -> int:
            """What the input service and then the display broker calculate."""
            return value * 65535 // 32767 * (size - 1) // 65535

        qmp = mock.Mock()
        pointer = Pointer(qmp, 1024, 768, tablet=True)
        for at in range(1024):
            pointer.move(at, at * 767 // 1023)
            x, y = (event["data"]["value"] for event in qmp.execute.call_args[0][1]["events"])
            self.assertEqual((pixel(x, 1024), pixel(y, 768)), (at, at * 767 // 1023))

    def test_wheel_and_other_buttons(self):
        qmp = mock.Mock()
        pointer = Pointer(qmp, 1024, 768, tablet=True)
        pointer.wheel(-2)
        pointer.click(5, 5, button="right")
        events = [call[0][1]["events"][0]["data"] for call in qmp.execute.call_args_list]
        self.assertEqual([event.get("button") for event in events],
                         ["wheel-down"] * 4 + [None] + ["right"] * 2)

    def test_chord_releases_the_other_way_around(self):
        qmp = mock.Mock()
        press_chord(qmp, ["alt", "tab"])
        events = [call[0][1]["events"][0]["data"] for call in qmp.execute.call_args_list]
        self.assertEqual([(event["key"]["data"], event["down"]) for event in events],
                         [("alt", True), ("tab", True), ("tab", False), ("alt", False)])

    def test_fingers(self):
        qmp = mock.Mock()
        Fingers(qmp, 1024, 768).slide([(10, 20), (30, 20)], [(10, 20), (1023, 767)], steps=2)
        pictures = [[event["data"] for event in call[0][1]["events"]]
                    for call in qmp.execute.call_args_list]
        self.assertEqual([picture[0]["type"] for picture in pictures],
                         ["begin", "update", "update", "end"])
        # Each finger says who it is, and then where it is, except when it is lifted
        self.assertEqual([len(picture) for picture in pictures], [6, 6, 6, 2])
        self.assertEqual([event["slot"] for event in pictures[0]], [0, 0, 0, 1, 1, 1])
        self.assertEqual([event["tracking-id"] for event in pictures[3]], [-1, -1])
        self.assertEqual([event["value"] for event in pictures[2][4:]], [32767, 32767])

    def test_input_marker_is_required(self):
        process = mock.Mock()
        process.poll.return_value = None
        with tempfile.TemporaryDirectory() as directory:
            log = Path(directory) / "serial.log"
            log.write_text("[gui] first-frame-presented frame=1\n")
            with self.assertRaisesRegex(GuiSmokeError, "input-observed"):
                wait_for_marker(log, process, 0.0, INPUT_MARKER)

    def test_input_marker_is_observed(self):
        process = mock.Mock()
        process.poll.return_value = None
        with tempfile.TemporaryDirectory() as directory:
            log = Path(directory) / "serial.log"
            log.write_text("[gui] input-observed\n")
            wait_for_marker(log, process, 1e20, INPUT_MARKER)

    def test_forced_termination_after_qmp_failure(self):
        process = mock.Mock()
        process.poll.return_value = None
        process.wait.side_effect = [subprocess.TimeoutExpired("qemu", 3), None]
        qmp = mock.Mock()
        qmp.execute.side_effect = GuiSmokeError("closed")
        self.assertTrue(stop_qemu(process, qmp))
        process.terminate.assert_called_once()

    def test_lost_quit_reply_is_a_clean_stop_when_qemu_exits(self):
        process = mock.Mock()
        process.poll.return_value = None
        qmp = mock.Mock()
        qmp.execute.side_effect = ConnectionResetError()
        self.assertFalse(stop_qemu(process, qmp))
        process.terminate.assert_not_called()


class IncrementalLogReaderTests(unittest.TestCase):
    def test_log_file_initially_absent(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "serial.log"
            reader = IncrementalLogReader(path)
            self.assertEqual(reader.read_new_content(), "")
            reader.close()

    def test_file_created_after_initialization(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "serial.log"
            reader = IncrementalLogReader(path)
            self.assertEqual(reader.read_new_content(), "")

            path.write_text("hello world")
            self.assertEqual(reader.read_new_content(), "hello world")
            reader.close()

    def test_incremental_appends(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "serial.log"
            path.write_text("first\n")
            reader = IncrementalLogReader(path)
            self.assertEqual(reader.read_new_content(), "first\n")

            with path.open("a") as f:
                f.write("second\n")
            self.assertEqual(reader.read_new_content(), "first\nsecond\n")
            reader.close()

    def test_marker_split_across_two_writes(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "serial.log"
            path.write_text("first part of ")
            reader = IncrementalLogReader(path)
            self.assertEqual(reader.read_new_content(), "first part of ")

            with path.open("a") as f:
                f.write("a marker")
            self.assertEqual(reader.read_new_content(), "first part of a marker")
            reader.close()

    def test_repeated_reads_with_no_new_data(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "serial.log"
            path.write_text("data\n")
            reader = IncrementalLogReader(path)
            self.assertEqual(reader.read_new_content(), "data\n")
            self.assertEqual(reader.read_new_content(), "data\n")
            reader.close()

    def test_overlap_buffer_behavior(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "serial.log"
            path.write_text("a" * 300)
            reader = IncrementalLogReader(path)

            content = reader.read_new_content(overlap=10)
            self.assertEqual(content, "a" * 300)

            with path.open("a") as f:
                f.write("b" * 5)
            self.assertEqual(reader.read_new_content(overlap=10), "a" * 10 + "b" * 5)
            reader.close()

    def test_proper_file_closure(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "serial.log"
            path.write_text("data")
            reader = IncrementalLogReader(path)
            reader.read_new_content()
            self.assertIsNotNone(reader.file)
            self.assertFalse(reader.file.closed)
            file_obj = reader.file
            reader.close()
            self.assertIsNone(reader.file)
            self.assertTrue(file_obj.closed)


if __name__ == "__main__":
    unittest.main()
