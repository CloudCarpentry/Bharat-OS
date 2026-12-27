def run(args):
    print("TARGET             ARCH      MEMORY      UI          RUNNER")
    print("desktop-x86_64           x86_64    MMU_FULL    GUI         QEMU")
    print("desktop-arm64            arm64     MMU_FULL    GUI         QEMU")
    print("desktop-riscv64          riscv64   MMU_FULL    GUI         QEMU")
    print("desktop-x86_64-full-gui  x86_64    MMU_FULL    GUI (4-CPU) QEMU")
    print("desktop-arm64-full-gui   arm64     MMU_FULL    GUI (4-CPU) QEMU")
    print("desktop-riscv64-full-gui riscv64   MMU_FULL    GUI (4-CPU) QEMU")
    print("controller-arm32   arm32     MPU         HEADLESS    QEMU")
    print("stm32f4-renode     arm32     MPU         HEADLESS    Renode")
    return 0

