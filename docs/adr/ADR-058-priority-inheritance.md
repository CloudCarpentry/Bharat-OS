---
title: Locks with priority inheritance
status: Accepted
owner: Kernel Working Group
last_updated: 2026-12-30
tags:
  - architecture
  - scheduler
  - real-time
see_also:
  - ../architecture/kernel/scheduler/realtime.md
  - ADR-057-time-budgets.md
---

# ADR-058: Locks with priority inheritance

## Context

An urgent thread that waits for a lock depends on the thread that has it. If that one has a low priority, every thread
in between can keep it from running, for a time without a limit. The kernel could not help, because a lock was only a
word at an address to it. Issue #1326 asks for response times that can be calculated.

## Decision

A new kind of lock says who has it, and the holder runs with at least the priority of whoever waits for it.

- **The lock word holds the number of the thread that has it**, and one bit that says that others wait. A free lock is
  taken and freed without the kernel, as before.
- **Two operations** on the program's own capability: `BH_PROCESS_OP_LOCK_WORD` (56) waits for the lock, and
  `BH_PROCESS_OP_UNLOCK_WORD` (57) passes it on. The SDK has `bh_rt_mutex_t` for them.
- **The kernel gives the lock to the next thread itself**, the one with the highest priority, or the longest wait among
  equals. It writes that thread into the word. So no other thread can take the lock in between, and those that still
  wait raise the right one.
- **It follows chains.** If the holder waits for another such lock, the holder of that one is raised too. A thread that
  would wait for itself in this way gets an error at once.
- **Only within one program.** A program cannot raise another one, and no thread gets more than the highest priority that
  its program has. [ADR-062](ADR-062-requests-with-the-callers-time.md) made one exception, for products that turn it on: a service, while
  a caller with a budget waits for it.
- **Each CPU changes only its own threads.** If the holder is on another CPU, that CPU gets a message, without a value.
  It looks at what counts when it reads the message, so the order of messages does not matter.
- **A holder that ends** without freeing the lock leaves an error to those who wait, because what the lock protects may be
  half changed.
- **Budgets stay in force.** A raised thread uses the budget of its program. Where budgets are required, it can go on after
  that only within the time that the product keeps for locks, see
  [ADR-057](ADR-057-time-budgets.md#time-that-a-product-keeps-for-locks).

- **Linux programs use the same mechanism** through the futex operations 6, 7 and 8. The kernel then also takes free
  locks, while the program does the same on another CPU, so it changes the word in one step (`user_word_replace()`).
  Only builds with Linux programs contain that. If the holder ends, a waiting thread gets the lock with
  `FUTEX_OWNER_DIED` set, because that is what Linux does.

## Alternatives

- **A fixed priority for each lock** needs two system calls for each use, and somebody has to know the highest priority
  of all users.
- **No other thread runs while a lock is held** delays urgent threads that never use the lock.
- **Changing `bh_mutex_t`** would change a lock that programs already use, and cost each thread one call for its number.

## Consequences

- The numbers 56 and 57, the layout of `bh_lock_request_t` and the bits of the lock word are part of the interface now.
- All waits for such locks of one program are in one queue of the kernel. A step takes longer the more threads of the
  program wait, and a program has few.
- What a lock adds to the priority does not move a thread to another CPU. For CPUs that accept only some priorities, a
  thread's own priority counts.
- With the scheduling policies that do not go by priority, `CLOUD_FAIR` and `EDF`, the lock works, but nobody is raised.
- Unused functions for priority inheritance are gone. They forgot all other locks of a thread when it freed one, and left
  a waiting thread in the queue of its old priority.
- Locks between programs, requests to services and `bh_condition_wait()` have no inheritance.
- How long a thread has a lock is up to the program. `bharat/rt_response.h` takes that time as `lock_us`. It has to be
  measured, and is no proven worst case.
