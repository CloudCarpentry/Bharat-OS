/* SPDX-License-Identifier: MIT */
#ifndef LINUX_SYSCALL_NUMBERS_ARM32_H
#define LINUX_SYSCALL_NUMBERS_ARM32_H

/* System calls of 32-bit ARM Linux programs (EABI), from <asm/unistd.h> */

#define LINUX_ARM32_SYS_EXIT               1
#define LINUX_ARM32_SYS_FORK               2
#define LINUX_ARM32_SYS_READ               3
#define LINUX_ARM32_SYS_WRITE              4
#define LINUX_ARM32_SYS_OPEN               5
#define LINUX_ARM32_SYS_CLOSE              6
#define LINUX_ARM32_SYS_EXECVE             11
#define LINUX_ARM32_SYS_CHDIR              12
#define LINUX_ARM32_SYS_GETPID             20
#define LINUX_ARM32_SYS_GETPPID            64
#define LINUX_ARM32_SYS_ACCESS             33
#define LINUX_ARM32_SYS_DUP                41
#define LINUX_ARM32_SYS_PIPE               42
#define LINUX_ARM32_SYS_BRK                45
#define LINUX_ARM32_SYS_IOCTL              54
#define LINUX_ARM32_SYS_DUP2               63
#define LINUX_ARM32_SYS_READLINK           85
#define LINUX_ARM32_SYS_MUNMAP             91
#define LINUX_ARM32_SYS_WAIT4              114
#define LINUX_ARM32_SYS_CLONE              120
#define LINUX_ARM32_SYS_UNAME              122
#define LINUX_ARM32_SYS_MPROTECT           125
#define LINUX_ARM32_SYS_MADVISE            220
#define LINUX_ARM32_SYS_WRITEV             146
#define LINUX_ARM32_SYS_SCHED_YIELD        158
#define LINUX_ARM32_SYS_NANOSLEEP          162
#define LINUX_ARM32_SYS_POLL               168
#define LINUX_ARM32_SYS_RT_SIGRETURN       173
#define LINUX_ARM32_SYS_PAUSE              29
#define LINUX_ARM32_SYS_KILL               37
#define LINUX_ARM32_SYS_SETPGID            57
#define LINUX_ARM32_SYS_GETPGRP            65
#define LINUX_ARM32_SYS_SETSID             66
#define LINUX_ARM32_SYS_GETPGID            132
#define LINUX_ARM32_SYS_GETSID             147
#define LINUX_ARM32_SYS_SIGRETURN          119
#define LINUX_ARM32_SYS_RT_SIGPENDING      176
#define LINUX_ARM32_SYS_RT_SIGTIMEDWAIT    177
#define LINUX_ARM32_SYS_RT_SIGQUEUEINFO    178
#define LINUX_ARM32_SYS_RT_SIGSUSPEND      179
#define LINUX_ARM32_SYS_SIGALTSTACK        186
#define LINUX_ARM32_SYS_TKILL              238
#define LINUX_ARM32_SYS_TGKILL             268
#define LINUX_ARM32_SYS_RT_SIGTIMEDWAIT_TIME64 421
#define LINUX_ARM32_SYS_RT_SIGACTION       174
#define LINUX_ARM32_SYS_RT_SIGPROCMASK     175
#define LINUX_ARM32_SYS_GETCWD             183
#define LINUX_ARM32_SYS_VFORK              190
#define LINUX_ARM32_SYS_UGETRLIMIT         191
#define LINUX_ARM32_SYS_MMAP2              192
#define LINUX_ARM32_SYS_STAT64             195
#define LINUX_ARM32_SYS_LSTAT64            196
#define LINUX_ARM32_SYS_FSTAT64            197
#define LINUX_ARM32_SYS_FCNTL64            221
#define LINUX_ARM32_SYS_GETTID             224
#define LINUX_ARM32_SYS_FUTEX              240
#define LINUX_ARM32_SYS_SCHED_GETAFFINITY  242
#define LINUX_ARM32_SYS_EXIT_GROUP         248
#define LINUX_ARM32_SYS_EPOLL_CREATE       250
#define LINUX_ARM32_SYS_EPOLL_CTL          251
#define LINUX_ARM32_SYS_EPOLL_WAIT         252
#define LINUX_ARM32_SYS_SET_TID_ADDRESS    256
#define LINUX_ARM32_SYS_CLOCK_GETTIME      263
#define LINUX_ARM32_SYS_CLOCK_NANOSLEEP    265
#define LINUX_ARM32_SYS_SOCKETPAIR         288
#define LINUX_ARM32_SYS_OPENAT             322
#define LINUX_ARM32_SYS_FSTATAT64          327
#define LINUX_ARM32_SYS_READLINKAT         332
#define LINUX_ARM32_SYS_FACCESSAT          334
#define LINUX_ARM32_SYS_PPOLL              336
#define LINUX_ARM32_SYS_EPOLL_PWAIT        346
#define LINUX_ARM32_SYS_TIMERFD_CREATE     350
#define LINUX_ARM32_SYS_EVENTFD            351
#define LINUX_ARM32_SYS_TIMERFD_SETTIME    353
#define LINUX_ARM32_SYS_TIMERFD_GETTIME    354
#define LINUX_ARM32_SYS_EVENTFD2           356
#define LINUX_ARM32_SYS_EPOLL_CREATE1      357
#define LINUX_ARM32_SYS_DUP3               358
#define LINUX_ARM32_SYS_PIPE2              359
#define LINUX_ARM32_SYS_PRLIMIT64          369
#define LINUX_ARM32_SYS_GETRANDOM          384
#define LINUX_ARM32_SYS_STATX              397
#define LINUX_ARM32_SYS_CLOCK_GETTIME64    403
#define LINUX_ARM32_SYS_CLOCK_NANOSLEEP_TIME64 407
#define LINUX_ARM32_SYS_TIMERFD_GETTIME64  410
#define LINUX_ARM32_SYS_TIMERFD_SETTIME64  411
#define LINUX_ARM32_SYS_PPOLL_TIME64       414
#define LINUX_ARM32_SYS_FUTEX_TIME64       422

/* The private calls have numbers far above the others. set_tls gets a free place in the
 * table, which is not a number that a program can use. */
#define LINUX_ARM32_PRIVATE_SET_TLS  0xF0005
#define LINUX_ARM32_PRIVATE_CACHEFLUSH 0xF0002U
#define LINUX_ARM32_ENTRY_SET_TLS    450
#define LINUX_ARM32_ENTRY_CACHEFLUSH 451

#endif /* LINUX_SYSCALL_NUMBERS_ARM32_H */
