/* LumanovOS programlari - Linux icin. Her bolum kendi sayfasinda baslar:
 * Linux ELF yukleyicisi dosyasi olmayan (yalnizca .bss) bir bolumun ilk sayfasini
 * sifirlarla esler; .bss salt okunur verilerle ayni sayfayi paylasirsa o veriler
 * (switch atlama tablolari dahil) silinir. -mcmodel=large: .lrodata/.ldata/.lbss de burada. */
ENTRY(_start)

SECTIONS
{
    . = 0x8000000000;
    .text : {
        KEEP(*(.text.start))
        *(.text .text.*)
    }
    .rodata ALIGN(4096) : { *(.rodata .rodata.* .lrodata .lrodata.*) }
    .data ALIGN(4096) : { *(.data .data.* .ldata .ldata.*) }
    .bss ALIGN(4096) : { *(.bss .bss.* .lbss .lbss.*) *(COMMON) *(LARGE_COMMON) }

    /DISCARD/ : { *(.comment) *(.eh_frame*) *(.note*) }
}
