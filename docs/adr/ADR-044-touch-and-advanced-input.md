---
title: Touch with Several Fingers and Advanced Input
status: Accepted
owner: Documentation Working Group
last_updated: 2026-04-25
tags:
  - docs
  - adr
see_also:
  - ADR-034-capability-mediated-gui-input-stream.md
  - ADR-042-user-space-input-devices.md
  - ADR-043-windows-of-several-programs.md
date: 2026-12-26
---
# Context

After ADR-043 a program got keys, the position of one pointer and the left button. A phone or a tablet needs several
fingers and a way to write without a keyboard, and a desktop needs the wheel, the other buttons and shortcuts.

# Decision

1. **A touch event says everything itself.** The input stream keeps its layout of 8 bytes. The new type
   `BH_INPUT_EVENT_TOUCH` has the finger and the part (X, Y or DOWN) in its code, for ten fingers. No event depends on
   an earlier one, as "the current slot" of Linux does, so a full queue can lose movements and never mixes up two
   fingers. The position comes before DOWN.
2. **`input_service` follows the fingers.** It reads the multi-touch protocol of the device, and sends a release later
   when its queue is full. When the device itself loses a release, because nobody emptied its queue in time, the next
   touch in the same place of its list has another number and ends the lost one.
3. **A finger belongs to the window that it touched first**, until it is lifted. One finger on a frame moves or closes
   the window, as the mouse does. A program gets positions in its own window, and learns nothing about other fingers.
4. **A window that loses the focus gets the release of everything it held**: keys, buttons and fingers.
5. **The wheel goes to the window below the pointer**, and its turns are added up while the program is busy. The right,
   middle and side buttons go to the program and never to the frame.
6. **The broker takes the shortcuts, programs do not see them.** Alt+Tab and Alt+Shift+Tab change the window, Alt+F4
   closes it, and Super+K shows or hides the keyboard on the screen. They work while a program hangs.
7. **The broker draws the keyboard on the screen, and it sends the codes of real keys.** A program says with
   `SetTextInput` that a text field has the focus. The keyboard comes when a finger touches such a window, and only
   after all fingers are lifted, so nothing moves away below a finger. A window that would be hidden moves up, and
   goes back afterwards.
8. **Gestures are recognised in the program**, in the LVGL adapter. The first finger is the pointer. The second one
   takes back its press and begins a gesture, with a movement, a scale and an angle. An object that does not use a
   gesture or the wheel passes it on to its parent, and at the end it scrolls.

# Security

- Only the broker reads all input. A program never gets the keys, fingers or shortcuts that are for another one.
- `SetTextInput` works on the window of the caller only. A program cannot make the keyboard appear: that needs a finger
  of the user in its window, or Super+K.
- No new rights or system calls were needed, and the kernel did not change.

# Consequences

- The QEMU targets for desktops and phones have `virtio-multitouch-pci` in addition to the tablet. It stands after the
  tablet, because QEMU sends the buttons of the mouse to the pointer device that started last.
- `experience/apps/pictures` is a third small program, which shows Anku and can be zoomed and turned. Notes has a menu
  for the right button or a long press.
- `tools/test/qemu_gui_smoke.py --input` uses the wheel, the right button, the shortcuts, the keyboard on the screen
  and two fingers, and compares pictures. Host tests cover the driver, the service, the broker and the adapter.

# Limits

- It was tested with QEMU devices and in host tests, not with a real touch screen.
- One touch screen works. Its area is the whole display, and it cannot be turned or calibrated.
- Both keyboards have the US layout. There is no input method for Hindi or other scripts yet.
- Pens with pressure, game controllers and touch screens on USB need a USB driver for them first.
- The shell has no text field, so it does not ask for the keyboard on the screen.

# Alternatives

- **The slots of Linux in the stream.** Rejected: one lost event would move the wrong finger.
- **Gestures in the broker.** Rejected: only the program knows if two fingers mean a zoom, two buttons or two sliders.
- **The keyboard on the screen as a program.** Rejected for now: it would need the right to send keys to other
  programs, and nothing else needs that.
