/* Linker script for Zefite OS x86-64 kernel */
OUTPUT_FORMAT(pei-x86-64)
ENTRY(_start)

SECTIONS
{
    /* Base memory address: 1 MiB physical load address */
    . = 0x100000;
    __kernel_start = .;

    .text ALIGN(4K) :
    {
        *(.text.boot)
        *(.text*)
    }

    .rodata ALIGN(4K) :
    {
        *(.rodata*)
        *(.rdata*)
    }

    .data ALIGN(4K) :
    {
        *(.data*)
    }

    .bss ALIGN(4K) :
    {
        *(.bss*)
        *(COMMON)
    }
    __kernel_end = .;

    /DISCARD/ :
    {
        *(.comment)
        *(.note*)
        *(.eh_frame*)
        *(.pdata*)
        *(.xdata*)
    }
}
