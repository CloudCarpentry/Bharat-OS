---
title: Choosing How a Program Is Copied
status: Accepted
owner: Documentation Working Group
last_updated: 2026-12-28
tags:
  - docs
  - adr
see_also:
  - ADR-051-copies-of-programs.md
  - ADR-054-shared-until-written.md
  - ../architecture/personalities/linux/running-linux-programs.md
date: 2026-12-28
---
# Context

Sharing pages until they are written makes `fork()` fast, and each first write afterwards slow. That is right for most
programs. A program with a deadline may want it the other way round, and a program that hands most of its memory to
children which write to it loses time by sharing.

# Decision

1. **The launcher decides before the program starts**, with `BH_PROCESS_OP_SET_COPY_STRATEGY` (52) on its capability to
   the program: automatic, shared or at once, and which of these the program may choose itself. Without the call it is
   automatic, and the program may not choose.
2. **The build and the hardware decide what is possible.** What cannot be done is refused when it is asked for, and
   nothing else is done instead. An MPU build refuses everything, a build without copy-on-write refuses "shared", and
   native programs refuse the operation, because they cannot copy themselves.
3. **Automatic means shared wherever the build can do it.** A finer rule needs numbers that support it.
4. **The strategy belongs to the program.** It stays over `execve()`, and children inherit it together with the
   permission to choose. What a child chooses does not change its parent.
5. **It never changes a limit.** Both programs pay for every page at the copy, whichever way it is made (ADR-054).
6. **A Linux program uses `/proc/bharat/copy`** for the strategy, because Linux has no call for it. A way that the launcher
   did not allow gives `EPERM`.
7. **For single areas it uses `madvise()`**, without permission, because this only gives the child less:
   `MADV_DONTFORK` leaves an area out, `MADV_WIPEONFORK` gives the child zeros. `MADV_DOFORK` and `MADV_KEEPONFORK` undo
   them. Any other advice fails with `EINVAL`, because the kernel would not follow it.
8. **The kernel knows two marks on a region and two ways to copy**, and nothing of Linux. The strategy is in the Linux
   part of a program (`linux_copy.h`), so a native build has only the range check of the operation.

# Consequences

- A program can leave out memory that belongs to a capability, which otherwise makes `fork()` fail.
- "At once" stops the home CPU for the whole copy, about 2.5 ms for each MiB on x86_64 in the emulator.
- `MADV_WIPEONFORK` is accepted for the image of a program too, where Linux refuses it.
