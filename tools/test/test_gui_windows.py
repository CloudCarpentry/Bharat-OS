import time
import unittest
from dataclasses import replace
from unittest import mock

from tools.test.gui_windows import (
    DARK_THEME,
    HOME,
    LIGHT_THEME,
    MENU,
    PLACES,
    SETTINGS,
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
SIDES = {"Notes": (460, 300), "Uptime": (320, 210), "Pictures": (300, 300),
         "Monitor": (420, 400), "Terminal": (580, 380)}
STEPS = ((358, 128), (486, 256), (614, 384))
KEYBOARD_TOP = 510
PANEL = 56
PROGRAMS_MENU = (0, 454, 240, 258)
CLOSED = (0, 0, 0, 0)


class Guest:
    """A desktop that is drawn as plain colours. It is the mouse and the fingers too.
    broken names the part that does not work."""

    def __init__(self, broken: str = ""):
        self.broken = broken
        self.log = ""
        self.windows: dict[str, Window] = {}
        self.order: list[str] = []  # the last one is above the others
        self.minimized: set[str] = set()
        self.opened = 0
        self.programs = False
        self.chosen = 0
        self.light = False
        self.set_programs(False)
        self.typed = 0
        self.answers = 0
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
            if name in self.minimized:
                continue
            window = self.windows[name]
            focus = 200 if name == self.order[-1] else 100
            fill(window.x, window.y - TITLE_HEIGHT, window.width, TITLE_HEIGHT,
                 (focus, len(name), 0))
            fill(window.x, window.y, window.width, window.height, (90 if self.light else 9, 9, len(name)))
            number = {"Notes": self.typed, "Pictures": self.zoom}.get(name, 0)
            fill(window.x + 12, window.y + window.height - 28, 8, 8, (number, 0, 0))
        if self.menu is not None:
            fill(*self.menu, 60, 60, (7, 7, 7))
        if self.keyboard:
            fill(0, KEYBOARD_TOP, SIZE[0], SIZE[1] - KEYBOARD_TOP, (5, 5, 5))
        return PpmImage(*SIZE, bytes(pixels))

    def window_at(self, x: int, y: int) -> Window | None:
        for name in reversed(self.order):
            if name in self.minimized:
                continue
            window = self.windows[name]
            if (0 <= x - window.x < window.width
                    and -TITLE_HEIGHT <= y - window.y < window.height):
                return window
        return None

    def raise_window(self, name: str) -> None:
        self.order.remove(name)
        self.order.append(name)

    # ---- the taskbar ----

    def set_programs(self, visible: bool) -> None:
        self.programs = visible
        self.chosen = 0
        place = ",".join(map(str, PROGRAMS_MENU if visible else CLOSED))
        self.log += f"[gui] front panel={PANEL} menu={place}\n"

    def start(self, name: str) -> None:
        self.set_programs(False)
        if self.broken == "start":
            return
        (x, y), (width, height) = STEPS[self.opened % len(STEPS)], SIDES[name]
        self.opened += 1
        x = min(x, SIZE[0] - width - 1)
        self.log += (f"DISPLAY_BROKER: WINDOW_SHOWN x={x} y={y} width={width} height={height} "
                     f"title={name}\n{name.upper()}: WINDOW_VISIBLE\n")
        if name == "Monitor":
            total = 100 if self.broken == "values" else 1000
            self.log += f"MONITOR: VALUES cpus=1 load=3 used=100 total={total} programs=6\n"
        self.windows[name] = find_windows(self.log)[name]
        self.order.append(name)

    def click_desktop(self, x: int, y: int) -> None:
        """What is not a window."""
        if y >= SIZE[1] - PANEL:
            if x < 160:
                self.set_programs(not self.programs)
            elif self.order and self.broken != "minimize":
                self.minimized ^= {self.order[0]}
        elif (x, y) == SETTINGS:
            self.log += "[gui] screen=5\n"
        elif (x, y) == HOME:
            self.log += "[gui] screen=1\n"
        elif (x, y) in (LIGHT_THEME, DARK_THEME) and self.broken != "theme":
            self.light = (x, y) == LIGHT_THEME

    # ---- the mouse ----

    def move(self, x: int, y: int) -> None:
        self.at = (x, y)

    def wheel(self, notches: int) -> None:
        window = self.window_at(*self.at)
        if self.broken != "wheel" and window is not None and window.title == "Pictures":
            self.zoom += notches

    def click(self, x: int, y: int, button: str = "left") -> None:
        left, top, width, height = PROGRAMS_MENU
        if self.programs and left <= x < left + width and top <= y < top + height:
            self.start(MENU[(y - top) * len(MENU) // height])
            return
        window = None if y >= SIZE[1] - PANEL else self.window_at(x, y)
        if window is None:
            self.click_desktop(x, y)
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
        if self.programs:
            self.start(MENU[keys.count("down")])
            return
        if self.order[-1] == "Terminal":
            self.answers += 200 if self.broken != "commands" else 5
            self.log += f"TERMINAL: ANSWERED characters={self.answers}\n"
        if self.broken != "keys" and self.order[-1] == "Notes":
            self.typed += len(keys)

    def chord(self, keys: list[str]) -> None:
        if keys == ["alt", "tab"] and self.broken != "switch":
            self.raise_window(self.order[-2])
        if keys == ["meta_l"] and self.broken != "menu key":
            self.set_programs(not self.programs)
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
        guest = Guest()
        kept = self.run_checks(guest)
        self.assertLessEqual({"programs-menu", "windows-minimized", "windows-light"}, set(kept))
        self.assertEqual(guest.order, [])

    def test_a_target_without_a_touch_screen(self):
        guest = Guest("pinch")
        self.assertNotIn("windows-gesture", self.run_checks(guest, touch=False))

    def test_each_broken_part_is_noticed(self):
        for broken, message in (
                ("drag", "new place"), ("keys", "takes the keys"),
                ("raise", "has the focus|takes the keys|new place"), ("switch", r"Alt\+Tab"),
                ("wheel", "the wheel"), ("menu", "MENU_OPEN"), ("no keyboard", "KEYBOARD_SHOWN"),
                ("screen keyboard", "takes the keys"), ("pinch", "scale=256"), ("crash", "ENDED"),
                ("start", "Notes opens"), ("menu key", "did not answer"),
                ("minimize", "hides the window"), ("theme", "light theme"),
                ("values", "the monitor shows"), ("commands", "the terminal shows")):
            with self.subTest(broken), self.assertRaisesRegex(WindowCheckError, message):
                self.run_checks(Guest(broken))

    def test_no_program_starts_by_itself(self):
        guest = Guest()
        guest.start("Uptime")
        with self.assertRaisesRegex(WindowCheckError, "nobody asked"):
            self.run_checks(guest)

    def test_the_places_leave_room(self):
        for name, (x, y) in PLACES.items():
            width, height = SIDES[name]
            self.assertTrue(0 < x < SIZE[0] - width and TITLE_HEIGHT <= y < SIZE[1] - PANEL - height)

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
