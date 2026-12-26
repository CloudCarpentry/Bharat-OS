"""Use the windows of a desktop target like a person would, and check the picture each time.

The programs are experience/apps/notes and experience/apps/uptime, and the display broker
logs where it puts each window.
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
TITLE_HEIGHT = 28  # core/services/system/display_broker/windows.h
CLOSE_MIDDLE = 16  # from the right end of the title to the middle of the close button
MOVED_TO = (238, 358)  # below the title of Uptime and left of its button, for each order
ENDED_MARKER = "DISPLAY_BROKER: WINDOW_OF_ENDED_PROGRAM_REMOVED"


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

    def covers(self, x: int, y: int) -> bool:
        return (0 <= x - self.x <= self.width
                and -TITLE_HEIGHT <= y - self.y <= self.height)

    def free_point(self, other: "Window") -> tuple[int, int]:
        """A point near a corner of the content that the other window cannot cover."""
        for x in (self.x + 60, self.x + self.width - 60):
            for y in (self.y + 40, self.y + self.height - 60):
                if not other.covers(x, y):
                    return x, y
        raise WindowCheckError(f"{other.title} covers {self.title}")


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


class Desktop:
    """capture() returns the picture and type_keys() presses keys, given as QEMU names."""

    def __init__(self, pointer, type_keys: Callable[[list[str]], None], capture: Callable,
                 wait_for: Callable[[str], None], deadline: float):
        self.pointer = pointer
        self.type_keys = type_keys
        self.capture = capture
        self.wait_for = wait_for
        self.deadline = deadline

    def type_text(self, notes: Window, keys: list[str]) -> None:
        """Type into Notes, and wait until it shows a new number of characters and then no
        other one for half a second."""
        area = count_area(notes)
        seen = crop(self.capture(), area)
        self.type_keys(keys)
        self.until("Notes takes the keys", lambda image: crop(image, area) != seen)
        while (now := crop(self.capture(), area)) != seen:
            seen = now
            time.sleep(0.5)

    def until(self, what: str, condition: Callable) -> None:
        """The guest draws some time after the input."""
        while not condition(self.capture()):
            if time.monotonic() >= self.deadline:
                raise WindowCheckError(f"this did not happen in time: {what}")
            time.sleep(0.1)


def count_area(notes: Window) -> tuple[int, int, int, int]:
    """The number of characters below the text. It has no blinking cursor."""
    return notes.x + 10, notes.y + notes.height - 32, 24, 24


def check_windows(desktop: Desktop, serial_log: Path, keep: Callable[[str], None]) -> None:
    """keep(name) stores the present picture for a person to look at."""
    windows = find_windows(serial_log.read_text(encoding="utf-8", errors="replace"))
    if set(windows) != {"Notes", "Uptime"}:
        raise WindowCheckError(f"expected the windows of Notes and Uptime, not {sorted(windows)}")
    notes, uptime = windows["Notes"], windows["Uptime"]

    # Typing goes to the window that was clicked. Either program can have opened its window
    # first, so either window can be the upper one.
    desktop.pointer.click(*notes.free_point(uptime))
    desktop.type_text(notes, [*"hello", "spc", *"windows"])
    keep("windows-typed")

    # A window follows the pointer, and what it covered is there again
    title = crop(desktop.capture(), notes.title_text())
    moved = replace(notes, x=MOVED_TO[0], y=MOVED_TO[1])
    desktop.pointer.drag((notes.x + 100, notes.y - 10), (moved.x + 100, moved.y - 10))
    desktop.until("Notes is at its new place",
                  lambda image: crop(image, moved.title_text()) == title)
    if crop(desktop.capture(), notes.title_text()) == title:
        raise WindowCheckError("Notes is still at its old place")
    notes = moved
    keep("windows-moved")

    # A click brings the other window to the front, and its title gets the focus colour
    before = crop(desktop.capture(), uptime.title_text())
    desktop.pointer.click(uptime.x + 20, uptime.y + 20)
    desktop.until("Uptime has the focus",
                  lambda image: crop(image, uptime.title_text()) != before)
    keep("windows-raised")

    # One program crashes, and the other one goes on
    focused = crop(desktop.capture(), uptime.title_text())
    desktop.pointer.click(uptime.x + uptime.width // 2, uptime.y + 153)
    desktop.wait_for("UPTIME: CRASHING_ON_REQUEST")
    desktop.wait_for(ENDED_MARKER)
    desktop.until("the window of the crashed program is gone",
                  lambda image: crop(image, uptime.title_text()) not in (before, focused))
    desktop.pointer.click(notes.x + 60, notes.y + 40)
    desktop.type_text(notes, ["end", "ret", *"still", "spc", *"here"])
    keep("windows-after-crash")

    # The close button ends the program
    desktop.pointer.click(notes.x + notes.width - CLOSE_MIDDLE, notes.y - TITLE_HEIGHT // 2)
    desktop.wait_for("NOTES: CLOSED")
    desktop.until("the window of Notes is gone",
                  lambda image: crop(image, notes.title_text()) != title)
    keep("windows-closed")
