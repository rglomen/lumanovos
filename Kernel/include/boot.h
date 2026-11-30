#pragma once
#include <stdint.h>

/* Stage 2 bootloader'in 0x5000 adresine biraktigi bilgi yapisi */
#define BOOT_MAGIC 0x534F4D4C   /* "LMOS" */
#define E820_MAX   128

enum {
    E820_USABLE   = 1,
    E820_RESERVED = 2,
    E820_ACPI     = 3,
    E820_NVS      = 4,
    E820_BAD      = 5,
};

struct e820_entry {
    uint64_t base;
    uint64_t length;
    uint32_t type;
    uint32_t acpi;
} __attribute__((packed));

#define BOOT_FLAG_TEXT  1   /* acilis menusunde "metin modu" secildi */
#define BOOT_MODES_ADDR 0x5E00    /* stage2: u32 sayi + {u16 w, u16 h} x 32 (VESA modlari) */
#define BOOT_FLAG_NOUSB 2
#define BOOT_FLAG_CD    4   /* CD/DVD (ISO) uzerinden acildi */
#define BOOT_FLAG_UEFI  8   /* x86_64 UEFI onyukleyici ile acildi */

struct boot_info {
    uint32_t magic;
    uint32_t mmap_count;
    uint32_t kernel_sectors;
    uint32_t boot_drive;
    uint64_t font_addr;     /* VGA BIOS 8x16 fontunun kopyasi (stage2) */
    uint64_t fb_addr;       /* VESA dogrusal framebuffer (0 = yok) */
    uint32_t fb_width, fb_height, fb_pitch, fb_bpp;   /* pitch: byte */
    uint64_t ramdisk_addr;  /* LumFS bolumunun RAM kopyasi (0 = yok) */
    uint64_t ramdisk_size;
    uint32_t flags;
    uint64_t rsdp_addr;     /* UEFI ACPI RSDP fiziksel adresi (0 = BIOS taramasi) */
    uint32_t pad;
    struct e820_entry mmap[E820_MAX];
} __attribute__((packed));
_Static_assert(__builtin_offsetof(struct boot_info, mmap) == 0x50, "stage2 ile ayni olmali");

extern struct boot_info *g_boot_info;
