/* Kullanici programlari 512 GB adresine linklenir (PML4[1], kernelden ayri) */
ENTRY(_start)

SECTIONS
{
    . = 0x8000000000;
    .text : {
        KEEP(*(.text.start))
        *(.text .text.*)
    }
    . = ALIGN(4096);
    .rodata : { *(.rodata .rodata.*) }
    . = ALIGN(4096);
    .data : { *(.data .data.*) }
    .bss : { *(.bss .bss.*) *(COMMON) }

    /DISCARD/ : { *(.comment) *(.eh_frame*) *(.note*) }
}
