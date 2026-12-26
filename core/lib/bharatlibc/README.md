# BharatLibC

The C library of Bharat-OS programs. It is one static library, `bharatlibc`, that uses the
native system calls and nothing else of the system.

| Header | What works |
| --- | --- |
| `string.h` | All of the memory and string functions declared there, also `strlcpy` and `strlcat` |
| `stdlib.h` | `malloc`, `calloc`, `realloc`, `aligned_alloc`, `free`; `strtol` and its family; `qsort`, `bsearch`; `exit`, `atexit`, `abort` |
| `stdio.h` | `printf` and its family with all conversions of C11 except `%a`, `%n` and `long double`; `stdout` and `stderr` |
| `time.h`, `unistd.h` | The monotonic clock, `nanosleep`, `write` to the console, `getpid`, `isatty` |

A function that is not declared in `include/standard` does not exist. Not there yet: files and
`stdin`, the time of day, `errno` for each thread, `_Thread_local`, `threads.h`, `math.h`,
`strtod`.

Linux and Android programs do not use this library, they bring their own. See
[C libraries of the personalities](../../../docs/architecture/c-library-model.md).

- [Architecture](docs/architecture.md): parts, start and end of a program, memory, threads
- [Building](docs/building.md), [Testing](docs/testing.md), [Porting](docs/porting-guide.md)
- [Profiles](docs/profile-model.md), [UAPI boundary](docs/uapi-boundary.md), [Extraction](docs/extraction-guide.md)
