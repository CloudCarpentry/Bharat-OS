---
title: Pages That Are Shared Until Written
status: Accepted
owner: Documentation Working Group
last_updated: 2026-12-28
tags:
  - docs
  - adr
see_also:
  - ADR-051-copies-of-programs.md
  - ../architecture/memory/demand-paging.md
  - ../architecture/memory/tlb-shootdown-contract.md
date: 2026-12-28
---
# Context

`fork()` copied all memory of a program at once (ADR-051). For a program with 16 MiB that took thirteen times as long as
on Linux, and most children replace their program or end before they write to much of it.

# Decision

1. **A copy uses the pages of the original until one of them writes.** `demand_copy_memory(to, from, how)` does it in
   either way. `DEMAND_COPY_NOW` stays, for builds without copy-on-write and as the reference for tests.
2. **Shared pages are in tables of the address space** (`mm/vm/shared_pages.h`), each one page for about 2 MiB. A page
   descriptor has room for one list only, and that list belongs to the region of the one owner. `page_t.ref_count` says
   how many spaces hold a page. All of them have the same home CPU, so no lock is needed. For another home the memory is
   copied at once.
3. **A shared page is read-only for everybody.** `fork()` returns only after every CPU that runs the original has
   forgotten that it could write.
4. **A write gives the writer a page of its own.** The old entry is taken away, the CPUs in the address space forget it,
   and then the new page appears. So no CPU reads the old page after another has written to the new one. The last holder
   keeps the page and gets back the right to write.
5. **The budget is charged at the copy.** Each program pays for every page it could need, so a write never fails for the
   limit. It can still fail if the machine has no memory. Then the program gets `SIGSEGV`, as for any other page.
6. **The kernel obeys the same rule.** A system call that writes to a shared page gives the program its own page first.
   A thread away from home asks the home CPU.
7. **Native builds have none of this code.** `BHARAT_ENABLE_COW` counts only together with the Linux layer. There is no
   native operation for it.

# Consequences

- The kernel pays one page of tables for each 2 MiB that are shared, in each program, within the program's limit.
- A child that writes all of its memory takes longer than with a copy at once: one page fault for each page.
- `BHARAT_ENABLE_COW=OFF` gives the old behaviour, for comparisons and for systems where the time of a write must not
  depend on an earlier `fork()`.
- A program cannot choose yet how it is copied. That needs an interface, which is to be proposed separately.
- Programs that start from the same image still have separate copies of its pages (ADR-052).
