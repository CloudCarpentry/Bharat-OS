"""The check that keeps floating point and vector registers out of the kernel."""

import re
from pathlib import Path

import pytest

from tools.build.check_vector_registers import NOT_64_BIT, find_uses

X86_64 = Path(__file__).resolve().parents[3] / "core/arch/x86/x86_64"


def listing(*instructions: str, function: str = "some_function") -> str:
    lines = [f"{0x1000:016x} <{function}>:"]
    lines += [f"    {0x1000 + 4 * i:x}:       {text}" for i, text in enumerate(instructions)]
    return "\n".join(lines)


@pytest.mark.parametrize("arch, instruction", [
    ("x86_64", "movups\t%xmm0, 0x10(%rdi)"),
    ("x86_64", "vmovdqu\t(%rsi), %ymm12"),
    ("x86_64", "vpaddd\t%zmm31, %zmm0, %zmm1"),
    ("x86_64", "movq\t%mm3, %rax"),
    ("x86_64", "fadd\t%st, %st(1)"),
    ("arm64", "stp\tq0, q1, [x0]"),
    ("arm64", "ldr\td8, [sp, #0x10]"),
    ("arm64", "movi\tv0.2d, #0000000000000000"),
    ("arm64", "fmov\ts31, w0"),
    ("arm64", "st1\t{ v2.16b }, [x1]"),
    ("arm64", "cnt\tv0.8b, v0.8b"),
    ("arm32", "vldmia\tr0!, {d0, d1, d2, d3}"),
    ("arm32", "vmov\ts31, r0"),
    ("arm32", "vst1.64\t{d16, d17}, [r1]"),
    ("arm32", "vmov.i32\tq8, #0x0"),
    ("riscv64", "vsetvli\tt0, a0, e64, m1, ta, ma"),
    ("riscv64", "vs1r.v\tv31, (a0)"),
    ("riscv64", "vl1re64.v\tv31, (a0)"),
    ("riscv64", "fsd\tf31, 264(a0)"),
])
def test_finds_a_use(arch, instruction):
    count, uses = find_uses(listing("nop", instruction), arch)
    assert count == 2
    assert list(uses) == ["some_function"]


@pytest.mark.parametrize("arch, instructions", [
    ("x86_64", ["rep\t\tmovsq\t(%rsi), %es:(%rdi)", "callq\t0x1000 <copy_%xmm0>", "movq\t%gs:0x8, %rax"]),
    ("arm64", ["ldp\tx0, x1, [sp, #0xd0]", "b\t0x10d8 <use_q0+0xd8>", "msr\tS3_0_C4_C6_0, x0",
               "mov\tw0, #0xd1                   // =d1", "bl\t0x40080000 <memcpy>"]),
    ("arm32", ["push\t{r4, r5, lr}", "ldr\tr0, [pc, #0xd0]         @ 0x400100d8 <use_d0>",
               "mcr\tp15, #0x0, r0, c1, c0, #0x2", "bl\t0x40010000 <memcpy>"]),
])
def test_accepts_general_registers(arch, instructions):
    count, uses = find_uses(listing(*instructions), arch)
    assert count == len(instructions)
    assert uses == {}


def test_only_the_thread_switch_may_use_them():
    text = listing("stp\tq0, q1, [x1]", function="arm64_fp_state_save")
    assert find_uses(text, "arm64")[1] == {}
    assert find_uses(text.replace("arm64_fp_state_save", "memcpy"), "arm64")[1] != {}


def test_riscv_save_restore_allowlist():
    text = listing("vs1r.v\tv0, (a0)", function="riscv_rvv_context_save")
    assert find_uses(text, "riscv64")[1] == {}
    assert find_uses(
        text.replace("riscv_rvv_context_save", "memcpy"), "riscv64"
    )[1] != {}


def test_skips_data_between_instructions():
    # Some versions of llvm-objdump print the bytes of data even with --no-show-raw-insn.
    data = "08 b9 0c 40  \t.word\t0x400cb908"
    assert find_uses(listing("ret", data), "arm64") == (1, {})
    assert find_uses(listing("ret", data, "ldr\tb9, [x0]"), "arm64")[1] != {}


def test_skips_only_code_that_is_not_64_bit():
    text = listing("unpckhps\t(%rax), %xmm0", function=".fill_pdt")
    assert find_uses(text, "x86_64")[1] == {}
    assert find_uses(text.replace(".fill_pdt", "_start64"), "x86_64")[1] != {}

    labels = set()
    for source in ("boot/boot.S", "ap_trampoline.S"):
        # The labels between .code16 or .code32 and .code64, and the one right before
        for part in re.split(r"\.section\s+", (X86_64 / source).read_text()):
            if not part.startswith(".text"):
                continue
            for code in re.findall(r"((?:[\w.]+:\s*)?\.code(?:16|32)\b.*?)(?:\.code64|\Z)", part, re.S):
                labels |= set(re.findall(r"^([\w.]+):", code, re.M))
    assert labels == NOT_64_BIT["x86_64"]
