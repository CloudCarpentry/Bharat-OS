"""Use the windows of a desktop target like a person would, and check the picture each time.

The programs are experience/apps/notes, uptime and pictures, and the display broker logs where
it puts each window.
"""

from __future__ import annotations

import re
import time
from collections.abc import Callable
from dataclasses import dataclass, replace
from pathlib import Path

WINDOW_PATTERN = re.compile(
    r"DISPLAY_BROKER: WINDOW_SHOWN x=(-?\d+) y=(-?\d+) width=(\d+) height=(\d+) title=(\w+)"
)
KEYBOARD_PATTERN = re.compile(r"DISPLAY_BROKER: KEYBOARD_SHOWN y=(\d+)\r?\n")
GESTURE_PATTERN = re.compile(r"PICTURES: GESTURE scale=(\d+) turn=(\d+)\r?\n")
TITLE_HEIGHT = 28  # core/services/system/display_broker/windows.h
CLOSE_MIDDLE = 16  # from the right end of the title to the middle of the close button
ENDED_MARKER = "DISPLAY_BROKER: WINDOW_OF_ENDED_PROGRAM_REMOVED"
# Where the windows are put first. Notes covers nothing that is used in the others.
PLACES = {"Pictures": (720, 420), "Notes": (238, 358), "Uptime": (400, 120)}
# core/services/system/display_broker/keyboard.c: the row, and the middle in 60ths of the width
KEYBOARD_KEYS = {"h": (2, 29), "i": (1, 36), "hide": (4, 4)}
KEYBOARD_ROW = 50


class WindowCheckError(RuntimeError):
    """What the user would see is wrong."""


@dataclass(frozen=True)
class Window:
    """The place of the content on the screen; the title is above it."""

    title: str
    x: int
    y: int
    width: int
    height: int

    def title_text(self) -> tuple[int, int, int, int]:
        """A part of the title that looks the same wherever the window is."""
        return self.x + 10, self.y - TITLE_HEIGHT + 6, 60, 16

    def caption(self) -> tuple[int, int, int, int]:
        """The number in the last line of Notes and Pictures. It has no blinking cursor."""
        return self.x + 10, self.y + self.height - 32, 24, 24

    def covers(self, x: int, y: int) -> bool:
        return (0 <= x - self.x <= self.width
                and -TITLE_HEIGHT <= y - self.y <= self.height)

    def title_point(self, others: list["Window"]) -> tuple[int, int] | None:
        """A point of the title, left of the close button, that no other window can cover."""
        y = self.y - TITLE_HEIGHT // 2
        for x in range(self.x + 20, self.x + self.width - 60, 20):
            if not any(other.covers(x, y) for other in others):
                return x, y
        return None


def find_windows(serial: str) -> dict[str, Window]:
    return {
        match[5]: Window(match[5], *(int(match[index]) for index in range(1, 5)))
        for match in WINDOW_PATTERN.finditer(serial)
    }


def crop(image, area: tuple[int, int, int, int]) -> bytes:
    """The pixels of x, y, width, height."""
    x, y, width, height = area
    if x < 0 or y < 0 or x + width > image.width or y + height > image.height:
        raise WindowCheckError(f"{area} is not inside the screen")
    rows = (image.pixels[3 * (row * image.width + x):3 * (row * image.width + x + width)]
            for row in range(y, y + height))
    return b"".join(rows)


@dataclass
class Desktop:
    """What a person has: eyes, a mouse, a keyboard, and fingers if the target has a touch
    screen. capture() returns the picture, chord() holds all keys but the last one, which it
    presses, and keep(name) stores the picture for a person to look at."""

    pointer: object
    fingers: object | None
    type_keys: Callable[[list[str]], None]
    chord: Callable[[list[str]], None]
    capture: Callable
    wait_for: Callable[[str], None]
    serial: Callable[[], str]
    keep: Callable[[str], None]
    deadline: float

    def find(self, pattern: re.Pattern[str]) -> list[str]:
        """The numbers of the last line in the log that fits, which may still be on its way."""
        while not (found := list(pattern.finditer(self.serial()))):
            if time.monotonic() >= self.deadline:
                raise WindowCheckError(f"this is not in the log: {pattern.pattern}")
            time.sleep(0.1)
        return list(found[-1].groups())

    def look(self, area: tuple[int, int, int, int]) -> bytes:
        return crop(self.capture(), area)

    def until(self, what: str, condition: Callable) -> None:
        """The guest draws some time after the input."""
        while not condition(self.capture()):
            if time.monotonic() >= self.deadline:
                raise WindowCheckError(f"this did not happen in time: {what}")
            time.sleep(0.1)

    def until_changed(self, what: str, area: tuple[int, int, int, int], before: bytes) -> None:
        self.until(what, lambda image: crop(image, area) != before)

    def settled(self, area: tuple[int, int, int, int]) -> bytes:
        """The picture of the area once it has not changed for half a second."""
        seen = self.look(area)
        while True:
            time.sleep(0.5)
            now = self.look(area)
            if now == seen:
                return seen
            seen = now

    def write(self, notes: Window, press: Callable[[], None]) -> None:
        """Press keys, and wait until Notes shows another number of characters."""
        before = self.look(notes.caption())
        press()
        self.until_changed("Notes takes the keys", notes.caption(), before)
        self.settled(notes.caption())


def put_in_place(desktop: Desktop, windows: dict[str, Window]) -> dict[str, Window]:
    """Drag every window by its title. The programs can have started in any order."""
    now = dict(windows)
    waiting = list(PLACES)
    while waiting:
        # Where a window is moved to can cover the title of another one, so take a free one
        for name in waiting:
            window = now[name]
            grip = window.title_point([other for other in now.values() if other is not window])
            if grip is not None:
                break
        else:
            raise WindowCheckError(f"the titles of {', '.join(waiting)} are covered")
        waiting.remove(name)
        x, y = PLACES[name]
        desktop.pointer.click(*grip)
        title = desktop.settled(window.title_text())
        moved = replace(window, x=x, y=y)
        desktop.pointer.drag(grip, (grip[0] + x - window.x, grip[1] + y - window.y))
        desktop.until(f"{name} is at its new place",
                      lambda image: crop(image, moved.title_text()) == title)
        now[name] = moved
    desktop.keep("windows-moved")
    return now


def check_focus(desktop: Desktop, notes: Window, uptime: Window) -> None:
    """Typing goes to the window that was clicked, and the title shows which one it is."""
    desktop.pointer.click(notes.x + 60, notes.y + 40)
    desktop.write(notes, lambda: desktop.type_keys([*"hello", "spc", *"windows"]))
    desktop.keep("windows-typed")
    before = desktop.look(uptime.title_text())
    desktop.pointer.click(uptime.x + 20, uptime.y + 20)
    desktop.until_changed("Uptime has the focus", uptime.title_text(), before)
    # And back, with the keys alone
    before = desktop.look(notes.title_text())
    desktop.chord(["alt", "tab"])
    desktop.until_changed("Alt+Tab goes back to Notes", notes.title_text(), before)
    desktop.write(notes, lambda: desktop.type_keys(["spc", *"again"]))


def check_mouse(desktop: Desktop, notes: Window, pictures: Window) -> None:
    before = desktop.settled(pictures.caption())
    desktop.pointer.move(pictures.x + 100, pictures.y + 100)
    desktop.pointer.wheel(3)
    desktop.until_changed("the wheel makes the picture larger", pictures.caption(), before)
    desktop.keep("windows-wheel")

    # Where the menu opens there is no text
    at = notes.x + 200, notes.y + 120
    area = (*at, 80, 80)
    before = desktop.settled(area)
    desktop.pointer.click(*at, button="right")
    desktop.wait_for("NOTES: MENU_OPEN")
    desktop.until_changed("the right button opens a menu", area, before)
    desktop.keep("windows-menu")
    desktop.pointer.click(notes.x + 20, notes.y + 200)
    desktop.until("a click beside the menu closes it", lambda image: crop(image, area) == before)


def keyboard_key(name: str, top: int, width: int) -> tuple[int, int]:
    row, middle = KEYBOARD_KEYS[name]
    return middle * width // 60, top + 4 + row * KEYBOARD_ROW + KEYBOARD_ROW // 2


def check_touch(desktop: Desktop, notes: Window, pictures: Window) -> None:
    fingers = desktop.fingers
    # A tap on something to write in brings a keyboard, and the window makes room for it
    title = desktop.settled(notes.title_text())
    fingers.tap(notes.x + 60, notes.y + 40)
    top = int(desktop.find(KEYBOARD_PATTERN)[0])
    lifted = replace(notes, y=min(notes.y, top - notes.height - 1))
    desktop.until("Notes makes room for the keyboard",
                  lambda image: crop(image, lifted.title_text()) == title)
    width = desktop.capture().width
    desktop.write(lifted, lambda: [fingers.tap(*keyboard_key(key, top, width)) for key in "hi"])
    desktop.keep("windows-keyboard")
    fingers.tap(*keyboard_key("hide", top, width))
    desktop.wait_for("DISPLAY_BROKER: KEYBOARD_HIDDEN")
    desktop.until("Notes goes back", lambda image: crop(image, notes.title_text()) == title)

    # Two fingers go apart and turn by a quarter
    x, y = pictures.x + 150, pictures.y + 120
    fingers.slide([(x - 30, y), (x + 30, y)], [(x, y - 60), (x, y + 60)])
    scale, turn = map(int, desktop.find(GESTURE_PATTERN))
    if scale < 256 * 2 or not 800 <= turn <= 1000:
        raise WindowCheckError(f"two fingers made scale={scale} turn={turn}")
    desktop.settled(pictures.caption())
    desktop.keep("windows-gesture")


def check_crash(desktop: Desktop, notes: Window, uptime: Window) -> None:
    """One program crashes, and the other ones go on."""
    desktop.pointer.click(uptime.x + 20, uptime.y + 20)
    title = desktop.settled(uptime.title_text())
    desktop.pointer.click(uptime.x + uptime.width // 2, uptime.y + 153)
    desktop.wait_for("UPTIME: CRASHING_ON_REQUEST")
    desktop.wait_for(ENDED_MARKER)
    desktop.until_changed("the window of the crashed program is gone", uptime.title_text(), title)
    desktop.pointer.click(notes.x + 60, notes.y + 40)
    desktop.write(notes, lambda: desktop.type_keys(["end", "ret", *"still", "spc", *"here"]))
    desktop.keep("windows-after-crash")


def check_closing(desktop: Desktop, notes: Window, pictures: Window) -> None:
    """The close button ends the program, and so does Alt+F4."""
    title = desktop.settled(notes.title_text())
    desktop.pointer.click(notes.x + notes.width - CLOSE_MIDDLE, notes.y - TITLE_HEIGHT // 2)
    desktop.wait_for("NOTES: CLOSED")
    desktop.until_changed("the window of Notes is gone", notes.title_text(), title)
    desktop.pointer.click(pictures.x + 20, pictures.y + 20)
    title = desktop.settled(pictures.title_text())
    desktop.chord(["alt", "f4"])
    desktop.wait_for("PICTURES: CLOSED")
    desktop.until_changed("the window of Pictures is gone", pictures.title_text(), title)
    desktop.keep("windows-closed")


def check_windows(desktop: Desktop) -> None:
    windows = find_windows(desktop.serial())
    if set(windows) != set(PLACES):
        raise WindowCheckError(f"expected the windows of {sorted(PLACES)}, not {sorted(windows)}")
    windows = put_in_place(desktop, windows)
    notes, uptime, pictures = windows["Notes"], windows["Uptime"], windows["Pictures"]
    check_focus(desktop, notes, uptime)
    check_mouse(desktop, notes, pictures)
    if desktop.fingers is not None:
        check_touch(desktop, notes, pictures)
    check_crash(desktop, notes, uptime)
    check_closing(desktop, notes, pictures)
