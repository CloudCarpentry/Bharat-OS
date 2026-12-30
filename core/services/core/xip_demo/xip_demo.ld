OUTPUT_ARCH(riscv)
ENTRY(_start)

SECTIONS {
  /* Placed at flash_origin (0x22000000) + slot (0x1000) + ELF file offset (0x1000) */
  . = 0x22002000;

  .text 0x22002000 : ALIGN(4096) {
    KEEP(*(.text.start))
    *(.text .text.*)
  }

  /* Separate 4 KiB PMP region for read-only Flash constants */
  .rodata 0x22003000 : ALIGN(4096) {
    *(.rodata .rodata.*)
    *(.srodata .srodata.*)
  }

  /* Rebased private SRAM window [0x0000, 0x1000) addressed via gp */
  .sdata 0x00000000 : AT(0x22004000) {
    PROVIDE(__global_pointer$ = 0x800);
    *(.sdata .sdata.*)
    *(.data .data.*)
  }

  .sbss : ALIGN(4) {
    *(.sbss .sbss.*)
    *(.bss .bss.*)
    *(COMMON)
  }

  /DISCARD/ : {
    *(.comment)
    *(.note*)
    *(.eh_frame*)
    *(.riscv.attributes)
  }
}
