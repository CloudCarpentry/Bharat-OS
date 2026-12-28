---
title: Copies of Programs
status: Accepted
owner: Documentation Working Group
last_updated: 2026-12-28
tags:
  - docs
  - adr
see_also:
  - ADR-050-waiting-for-kernel-objects.md
  - ../architecture/personalities/linux/running-linux-programs.md
date: 2026-12-28
---
# Context

Linux programs start others with `fork()`, which copies the caller. Native programs start an image explicitly and give
it chosen capabilities. The kernel needs a mechanism for the first way that does not weaken the second.

# Decision

1. **The kernel can copy the calling program** (`process/process_copy.h`): its private memory, and the registers of one
   thread. Only a personality can ask for it. There is no native operation, and no number or layout that programs see.
2. **A copy gets no capability.** Its table is empty. What it inherits, the personality gives it one by one, after its
   own checks. Memory that belongs to a capability is not copied, and the whole call is refused.
3. **The copy counts against the limits of the original.** Both use one memory account, so a program cannot get more
   memory, threads or programs by copying itself.
4. **Nothing half finished stays.** The copy cannot run before all of it exists. A failure at any point destroys it.
5. **Parent and child are a matter of the personality.** The kernel notifies a `wait_source_t` when the last thread of a
   program is gone, and keeps the program until it is asked for. If it is marked as `unattended`, the kernel destroys it.
6. **The copy has the home CPU of the original,** so everything that both use stays with one owner.
7. **All memory is copied at once for now.** Every region of the copy lists its pages, as copy-on-write needs. That is
   required for builds with an MMU, and must behave like this version, which stays as the reference.
8. **Without address translation the call is refused** (`K_ERR_UNSUPPORTED`). On an MPU two programs cannot have
   different memory at the same address.

# Consequences

- The cost of a copy grows with the memory of the program, and its home CPU does nothing else meanwhile. The numbers are
  in the pull request and can be measured again with `fork_exit_wait.*` in `quality/benchmarks/linux`.
- An ended program keeps its memory until its parent asks for it. Its files close at once, because others wait for that.
- A family of programs cannot spread its home over several CPUs. Its threads can.
