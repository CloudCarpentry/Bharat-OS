import time
import unittest
from dataclasses import replace
from itertools import permutations
from unittest import mock

from tools.test.gui_windows import (
    PLACES,
    TITLE_HEIGHT,
    Desktop,
    Window,
    WindowCheckError,
    check_windows,
    crop,
    find_windows,
    keyboard_key,
)
from tools.test.qemu_gui_smoke import PpmImage

SIZE = (1024, 768)
SIDES = {"Notes": (460, 300), "Uptime": (320, 210), "Pictures": (300, 300)}
STEPS = ((358, 128), (486, 256), (614, 384))
KEYBOARD_TOP = 510


def log_of(order: tuple[str, ...]) -> str:
    """What the display broker logs when the windows open in this order."""
    lines = ""
    for name, (x, y) in zip(order, STEPS):
        width, height = SIDES[name]
        x = min(x, SIZE[0] - width - 1)
        lines += f"DISPLAY_BROKER: WINDOW_SHOWN x={x} y={y} width={width} height={height} title={name}\n"
    return lines


class Guest:
    """A desktop with three windows, drawn as plain colours. It is the mouse and the fingers
    too. broken names the part that does not work."""

    def __init__(self, broken: str = "", order: tuple[str, ...] = tuple(SIDES),
                 upper: tuple[str, ...] | None = None):
        self.broken = broken
        self.log = log_of(order)
        self.windows = find_windows(self.log)
        self.order = list(upper or order)
        self.typed = 0
        self.zoom = 0
        self.menu: tuple[int, int] | None = None
        self.keyboard = False
        self.lifted = 0
        self.at = (0, 0)

    def capture(self) -> PpmImage:
        pixels = bytearray(b"\x01\x01\x01" * (SIZE[0] * SIZE[1]))

        def fill(x, y, width, height, color):
            for row in range(max(y, 0), min(y + height, SIZE[1])):
                start = 3 * (row * SIZE[0] + x)
                pixels[start:start + 3 * width] = bytes(color) * width

        for name in self.order:
            window = self.windows[name]
            focus = 200 if name == self.order[-1] else 100
            fill(window.x, window.y - TITLE_HEIGHT, window.width, TITLE_HEIGHT,
                 (focus, len(name), 0))
            fill(window.x, window.y, window.width, window.height, (9, 9, len(name)))
            number = {"Notes": self.typed, "Pictures": self.zoom}.get(name, 0)
            fill(window.x + 12, window.y + window.height - 28, 8, 8, (number, 0, 0))
        if self.menu is not None:
            fill(*self.menu, 60, 60, (7, 7, 7))
        if self.keyboard:
            fill(0, KEYBOARD_TOP, SIZE[0], SIZE[1] - KEYBOARD_TOP, (5, 5, 5))
        return PpmImage(*SIZE, bytes(pixels))

    def window_at(self, x: int, y: int) -> Window | None:
        for name in reversed(self.order):
            window = self.windows[name]
            if (0 <= x - window.x < window.width
                    and -TITLE_HEIGHT <= y - window.y < window.height):
                return window
        return None

    def raise_window(self, name: str) -> None:
        self.order.remove(name)
        self.order.append(name)

    # ---- the mouse ----

    def move(self, x: int, y: int) -> None:
        self.at = (x, y)

    def wheel(self, notches: int) -> None:
        window = self.window_at(*self.at)
        if self.broken != "wheel" and window is not None and window.title == "Pictures":
            self.zoom += notches

    def click(self, x: int, y: int, button: str = "left") -> None:
        window = self.window_at(x, y)
        if window is None:
            return
        if button == "right":
            if self.broken != "menu":
                self.menu = (x, y)
                self.log += "NOTES: MENU_OPEN\n"
            return
        self.menu = None
        if self.broken != "raise":
            self.raise_window(window.title)
        if window.title == "Uptime" and y > window.y + 130:
            self.log += "UPTIME: CRASHING_ON_REQUEST\n"
            if self.broken != "crash":
                self.order.remove("Uptime")
                self.log += "DISPLAY_BROKER: WINDOW_OF_ENDED_PROGRAM_REMOVED\n"
        if y < window.y and x > window.x + window.width - 30:
            self.close(window.title)

    def close(self, name: str) -> None:
        self.order.remove(name)
        self.log += f"{name.upper()}: CLOSED\n"

    def drag(self, start: tuple[int, int], end: tuple[int, int]) -> None:
        window = self.window_at(*start)
        if self.broken != "drag":
            self.windows[window.title] = replace(
                window, x=window.x + end[0] - start[0], y=window.y + end[1] - start[1])

    # ---- the keyboard ----

    def type_keys(self, keys: list[str]) -> None:
        if self.broken != "keys" and self.order[-1] == "Notes":
            self.typed += len(keys)

    def chord(self, keys: list[str]) -> None:
        if keys == ["alt", "tab"] and self.broken != "switch":
            self.raise_window(self.order[-2])
        if keys == ["alt", "f4"]:
            self.close(self.order[-1])

    # ---- the fingers ----

    def show_keyboard(self, visible: bool) -> None:
        self.keyboard = visible
        notes = self.windows["Notes"]
        if visible:
            self.lifted = notes.y - (KEYBOARD_TOP - notes.height - 1)
        self.windows["Notes"] = replace(notes, y=notes.y + (-self.lifted if visible else self.lifted))
        self.log += (f"DISPLAY_BROKER: KEYBOARD_SHOWN y={KEYBOARD_TOP}\n" if visible
                     else "DISPLAY_BROKER: KEYBOARD_HIDDEN\n")

    def tap(self, x: int, y: int) -> None:
        if self.keyboard and y >= KEYBOARD_TOP:
            if (x, y) == keyboard_key("hide", KEYBOARD_TOP, SIZE[0]):
                self.show_keyboard(False)
            elif self.broken != "screen keyboard":
                self.typed += 1
        elif self.window_at(x, y).title == "Notes" and self.broken != "no keyboard":
            self.show_keyboard(True)

    def slide(self, start: list[tuple[int, int]], end: list[tuple[int, int]]) -> None:
        self.raise_window(self.window_at(*start[0]).title)
        self.log += f"PICTURES: GESTURE scale={256 if self.broken == 'pinch' else 768} turn=900\n"

    def wait_for(self, marker: str) -> None:
        if marker not in self.log:
            raise WindowCheckError(f"no {marker}")


class WindowChecks(unittest.TestCase):
    def run_checks(self, guest: Guest, touch: bool = True) -> list[str]:
        kept: list[str] = []
        now = [0.0]

        def pause(seconds: float) -> None:
            now[0] += seconds

        with mock.patch.object(time, "sleep", pause), \
                mock.patch.object(time, "monotonic", lambda: now[0]):
            check_windows(Desktop(
                pointer=guest, fingers=guest if touch else None, type_keys=guest.type_keys,
                chord=guest.chord, capture=guest.capture, wait_for=guest.wait_for,
                serial=lambda: guest.log, keep=kept.append, deadline=20.0))
        return kept

    def test_a_working_desktop_passes(self):
        """The programs can open their windows in any order."""
        for order in permutations(SIDES):
            with self.subTest(order=order):
                guest = Guest("", order)
                self.assertEqual(len(self.run_checks(guest)), 8)
                self.assertEqual(guest.order, [])

    def test_a_target_without_a_touch_screen(self):
        guest = Guest("pinch")
        self.assertNotIn("windows-gesture", self.run_checks(guest, touch=False))

    def test_each_broken_part_is_noticed(self):
        for broken, message in (
                ("drag", "new place"), ("keys", "takes the keys"),
                ("raise", "has the focus|takes the keys|new place"), ("switch", r"Alt\+Tab"),
                ("wheel", "the wheel"), ("menu", "MENU_OPEN"), ("no keyboard", "KEYBOARD_SHOWN"),
                ("screen keyboard", "takes the keys"), ("pinch", "scale=256"), ("crash", "ENDED")):
            with self.subTest(broken), self.assertRaisesRegex(WindowCheckError, message):
                self.run_checks(Guest(broken))

    def test_all_windows_must_be_there(self):
        guest = Guest()
        guest.log = guest.log.splitlines()[0]
        with self.assertRaisesRegex(WindowCheckError, "Notes"):
            self.run_checks(guest)

    def test_the_places_leave_room(self):
        for name, (x, y) in PLACES.items():
            width, height = SIDES[name]
            self.assertTrue(0 < x < SIZE[0] - width and TITLE_HEIGHT <= y < SIZE[1] - height)

    def test_a_covered_title_has_no_point(self):
        small = Window("Notes", 100, 100, 200, 100)
        self.assertEqual(small.title_point([Window("Uptime", 50, 50, 100, 400)]), (160, 86))
        self.assertIsNone(small.title_point([Window("Uptime", 50, 50, 400, 400)]))

    def test_crop(self):
        image = PpmImage(3, 2, bytes(range(18)))
        self.assertEqual(crop(image, (1, 0, 2, 2)), bytes([*range(3, 9), *range(12, 18)]))
        with self.assertRaises(WindowCheckError):
            crop(image, (2, 0, 2, 1))


if __name__ == "__main__":
    unittest.main()
