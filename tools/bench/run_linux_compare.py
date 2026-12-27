#!/usr/bin/env python3
"""Measures Linux in the emulator that the SMP benchmark uses, and what an idle system costs.

The results are QEMU software paths. Compare them only with a run on the same host.
"""
import argparse
import os
import pathlib
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
SOURCE = ROOT / "quality/benchmarks/linux/linux_compare.c"
QEMU = ["qemu-system-x86_64", "-machine", "q35", "-m", "512M", "-smp", "4",
        "-nographic", "-no-reboot"]


def cpio(entries):
    """An initramfs (newc) from (name, mode, data, major, minor)."""
    archive = b""
    for inode, (name, mode, data, major, minor) in enumerate(
            [*entries, ("TRAILER!!!", 0, b"", 0, 0)], 1):
        path = name.encode() + b"\0"
        fields = (inode, mode, 0, 0, 1, 0, len(data), 0, 0, major, minor, len(path), 0)
        head = b"070701" + b"".join(b"%08x" % field for field in fields) + path
        archive += head + b"\0" * (-len(head) % 4) + data + b"\0" * (-len(data) % 4)
    return archive


def idle_percent(pid, seconds):
    """Share of one host CPU that the emulator uses."""
    def used():
        stat = pathlib.Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()
        return (int(stat[11]) + int(stat[12])) / os.sysconf("SC_CLK_TCK")
    before = used()
    time.sleep(seconds)
    return 100.0 * (used() - before) / seconds


def run(command, last_line, settle, idle_seconds, timeout):
    """Prints the results, waits for last_line and then measures the idle system."""
    with tempfile.TemporaryFile("w+", errors="replace") as log:
        process = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=log,
                                   stderr=subprocess.STDOUT)
        try:
            deadline = time.monotonic() + timeout
            text = ""
            while last_line not in text:
                if process.poll() is not None or time.monotonic() > deadline:
                    print(text[-2000:], file=sys.stderr)
                    return 1
                time.sleep(1)
                log.seek(0)
                text = log.read()
            print("\n".join(line for line in text.splitlines() if "LINUX_BENCH" in line))
            if "LINUX_BENCH: FAILED" in text:
                return 1
            time.sleep(settle)
            print(f"idle: {idle_percent(process.pid, idle_seconds):.1f} % of one host CPU")
            return 0
        finally:
            process.kill()
            process.wait()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    what = parser.add_mutually_exclusive_group(required=True)
    what.add_argument("--kernel", type=pathlib.Path, help="x86_64 Linux kernel (vmlinuz)")
    what.add_argument("--idle-of", type=pathlib.Path, metavar="BUILD",
                      help="build directory of x86_64_desktop_smp_headless")
    parser.add_argument("--idle-seconds", type=int, default=20)
    parser.add_argument("--timeout", type=int, default=200)
    args = parser.parse_args()

    if args.idle_of:
        command = [*QEMU, "-kernel", str(args.idle_of / "kernel/kernel.elf32"), "-initrd",
                   f"{args.idle_of / 'packaged/init_module.bin'} services/init"]
        return run(command, "USER_INIT: ALL_CPUS_OK", 10, args.idle_seconds, args.timeout)

    with tempfile.TemporaryDirectory() as directory:
        program = pathlib.Path(directory, "init")
        subprocess.run(["gcc", "-O2", "-static", "-pthread",
                        "-I", str(ROOT / "core/lib/include"), str(SOURCE), "-o", str(program)],
                       check=True)
        initrd = pathlib.Path(directory, "initrd")
        initrd.write_bytes(cpio([("dev", 0o40755, b"", 0, 0),
                                 ("dev/console", 0o20600, b"", 5, 1),
                                 ("init", 0o100755, program.read_bytes(), 0, 0)]))
        command = [*QEMU, "-kernel", str(args.kernel), "-initrd", str(initrd), "-append",
                   "console=ttyS0 quiet mitigations=off"]
        return run(command, "LINUX_BENCH: DONE", 10, args.idle_seconds, args.timeout)


if __name__ == "__main__":
    sys.exit(main())
