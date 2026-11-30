ENTRY(_start)

SECTIONS
{
    . = 0x100000;               /* kernel 1 MB'a yuklenir */
    __kernel_start = .;

    .text : {
        *(.text.entry)          /* _start en basta olmali */
        *(.text .text.*)
    }
    .rodata : ALIGN(16) { *(.rodata .rodata.*) }
    .data   : ALIGN(16) { *(.data .data.*) }

    .bss : ALIGN(4096) {
        __bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        __bss_end = .;
    }

    . = ALIGN(4096);
    __kernel_end = .;

    /DISCARD/ : { *(.comment) *(.eh_frame*) *(.note*) }
}
