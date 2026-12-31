OUTPUT_FORMAT("elf32-littleriscv")
OUTPUT_ARCH(riscv)
ENTRY(_start)

SECTIONS
{
    /* A machine mode kernel has no firmware below it and starts at the reset target. */
    . = DEFINED(BH_KERNEL_LOAD_BASE) ? BH_KERNEL_LOAD_BASE : 0x80200000;

    .text ALIGN(4096) :
    {
        KEEP(*(.text.init))
        *(.text)
        *(.text.*)
        *(.fixup)
    }

    .rodata ALIGN(4096) :
    {
        *(.rodata)
        *(.rodata.*)

        . = ALIGN(8);
        __ex_table_start = .;
        KEEP(*(__ex_table))
        __ex_table_end = .;
        ASSERT((__ex_table_end - __ex_table_start) % 12 == 0, "corrupt exception table");

        . = ALIGN(8);
        __start_bharat_services = .;
        KEEP(*(bharat_services))
        __stop_bharat_services = .;


        . = ALIGN(8);
        __kern_tests_start = .;
        KEEP(*(.kern_tests))
        __kern_tests_end = .;

        . = ALIGN(8);
        __subsys_tests_start = .;
        KEEP(*(.subsys_tests))
        __subsys_tests_end = .;
    }

    .data ALIGN(4096) :
    {
        __data_start = .;
        *(.data)
        *(.data.*)
        __data_end = .;
    }
    __data_load = LOADADDR(.data);

    .bss ALIGN(4096) :
    {
        bss_start = .;
        *(.bss)
        *(.bss.*)
        *(COMMON)
        bss_end = .;
    }

    .pstore ALIGN(4096) (NOLOAD) :
    {
        _pstore_start = .;
        *(.pstore)
        . = . + 4096; /* Reserve 4KB for crash logs */
        _pstore_end = .;
    }

    . = ALIGN(4096);
    _end = .;

    /DISCARD/ :
    {
        *(.comment)
        *(.eh_frame)
        *(.note*)
    }
}
