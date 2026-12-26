import tempfile
import time
import unittest
from dataclasses import replace
from pathlib import Path

from tools.test.gui_windows import (
    TITLE_HEIGHT,
    Desktop,
    Window,
    WindowCheckError,
    check_windows,
    crop,
    find_windows,
)
from tools.test.qemu_gui_smoke import PpmImage

LOG = """DISPLAY_BROKER: WINDOW_SHOWN x=358 y=128 width=460 height=300 title=Notes
DISPLAY_BROKER: WINDOW_SHOWN x=486 y=256 width=320 height=210 title=Uptime
"""
LOG_UPTIME_FIRST = """DISPLAY_BROKER: WINDOW_SHOWN x=358 y=128 width=320 height=210 title=Uptime
DISPLAY_BROKER: WINDOW_SHOWN x=486 y=256 width=460 height=300 title=Notes
"""
SIZE = (1024, 768)


class Guest:
    """A desktop with two windows, drawn as plain colours."""

    def __init__(self, broken: str = "", log: str = LOG,
                 order: tuple[str, str] = ("Notes", "Uptime")):
        self.broken = broken
        self.windows = find_windows(log)
        self.order = list(order)
        self.typed = 0
        self.log = ""

    def capture(self) -> PpmImage:
        pixels = bytearray(b"\x01\x01\x01" * (SIZE[0] * SIZE[1]))

        def fill(x, y, width, height, color):
            for row in range(y, y + height):
                start = 3 * (row * SIZE[0] + x)
                pixels[start:start + 3 * width] = bytes(color) * width

        for name in self.order:
            window = self.windows[name]
            focus = 200 if name == self.order[-1] else 100
            fill(window.x, window.y - TITLE_HEIGHT, window.width, TITLE_HEIGHT,
                 (focus, len(name), 0))
            fill(window.x, window.y, window.width, window.height, (9, 9, len(name)))
            if name == "Notes":
                fill(window.x + 12, window.y + window.height - 28, 8, 8, (self.typed, 0, 0))
        return PpmImage(*SIZE, bytes(pixels))

    def window_at(self, x: int, y: int) -> Window | None:
        for name in reversed(self.order):
            window = self.windows[name]
            if (0 <= x - window.x < window.width
                    and -TITLE_HEIGHT <= y - window.y < window.height):
                return window
        return None

    def click(self, x: int, y: int) -> None:
        window = self.window_at(x, y)
        if window is None:
            return
        if self.broken != "raise":
            self.order.remove(window.title)
            self.order.append(window.title)
        if window.title == "Uptime" and y > window.y + 130:
            self.log += "UPTIME: CRASHING_ON_REQUEST\n"
            if self.broken != "crash":
                self.order.remove("Uptime")
                self.log += "DISPLAY_BROKER: WINDOW_OF_ENDED_PROGRAM_REMOVED\n"
        if y < window.y and x > window.x + window.width - 30:
            self.order.remove(window.title)
            self.log += "NOTES: CLOSED\n"

    def drag(self, start: tuple[int, int], end: tuple[int, int]) -> None:
        window = self.window_at(*start)
        if self.broken != "drag":
            self.windows[window.title] = replace(
                window, x=window.x + end[0] - start[0], y=window.y + end[1] - start[1])

    def type_keys(self, keys: list[str]) -> None:
        if self.broken != "keys" and self.order[-1] == "Notes":
            self.typed += len(keys)

    def wait_for(self, marker: str) -> None:
        if marker not in self.log:
            raise WindowCheckError(f"no {marker}")


class WindowChecks(unittest.TestCase):
    def run_checks(self, guest: Guest, log: str = LOG) -> list[str]:
        kept: list[str] = []
        with tempfile.TemporaryDirectory() as directory:
            serial = Path(directory) / "serial.log"
            serial.write_text(log)
            desktop = Desktop(guest, guest.type_keys, guest.capture, guest.wait_for,
                              time.monotonic() + (0.3 if guest.broken else 30))
            check_windows(desktop, serial, kept.append)
        return kept

    def test_a_working_desktop_passes(self):
        for log in (LOG, LOG_UPTIME_FIRST):
            for order in (("Notes", "Uptime"), ("Uptime", "Notes")):
                with self.subTest(log=log, order=order):
                    guest = Guest("", log, order)
                    self.assertEqual(len(self.run_checks(guest, log)), 5)
                    self.assertEqual(guest.order, [])

    def test_a_covered_window_has_no_free_point(self):
        small = Window("Notes", 100, 100, 100, 100)
        with self.assertRaisesRegex(WindowCheckError, "covers"):
            small.free_point(Window("Uptime", 50, 50, 400, 400))

    def test_each_broken_part_is_noticed(self):
        for broken, message in (("keys", "takes the keys"), ("drag", "new place"),
                                ("raise", "has the focus|takes the keys"), ("crash", "ENDED")):
            with self.subTest(broken), self.assertRaisesRegex(WindowCheckError, message):
                self.run_checks(Guest(broken))

    def test_both_windows_must_be_there(self):
        with self.assertRaisesRegex(WindowCheckError, "Notes and Uptime"):
            self.run_checks(Guest(), LOG.splitlines()[0])

    def test_crop(self):
        image = PpmImage(3, 2, bytes(range(18)))
        self.assertEqual(crop(image, (1, 0, 2, 2)), bytes([*range(3, 9), *range(12, 18)]))
        with self.assertRaises(WindowCheckError):
            crop(image, (2, 0, 2, 1))


if __name__ == "__main__":
    unittest.main()
