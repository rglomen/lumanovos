#!/usr/bin/env python3
"""LumanovOS UEFI EFI Sistem Bolumu (ESP) FAT16 imaj ureticisi.

Kullanim: mkefiboot.py <cikti_efiboot.img> <BOOTX64.EFI> <kernel.bin>

Duzen (4 MB = 8192 x 512B sektor, 8095 kume -> standart FAT16):
  \\EFI\\BOOT\\BOOTX64.EFI
  \\EFI\\LUMANOV\\KERNEL.BIN
Harici mtools/hdiutil gerektirmez; EDK2 OVMF, VirtualBox, VMware ve gercek UEFI
anakartlarin FatDxe surucusuyle %100 uyumludur.
"""
import os
import struct
import sys

SECTOR = 512
TOTAL_SECTORS = 8192        # 4 MB -> 8095 kume (4085..65524 arasi, kesin FAT16)
RSVD_SECTORS = 1
NUM_FATS = 2
FAT_SECTORS = 32
ROOT_ENTRIES = 512
ROOT_SECTORS = (ROOT_ENTRIES * 32) // SECTOR
DATA_START = RSVD_SECTORS + NUM_FATS * FAT_SECTORS + ROOT_SECTORS   # sektor 97


def dirent_83(name8: bytes, ext3: bytes, attr: int, cluster: int, size: int) -> bytes:
    assert len(name8) == 8 and len(ext3) == 3
    # Tarih: 2026-01-01 ( ((2026-1980)<<9) | (1<<5) | 1 = 0x5C21 )
    date = 0x5C21
    time_v = 0x0000
    return struct.pack(
        "<8s3sBBBHHHHHHHI",
        name8, ext3, attr, 0, 0,
        time_v, date, date,
        (cluster >> 16) & 0xFFFF,
        time_v, date,
        cluster & 0xFFFF,
        size,
    )


def main():
    if len(sys.argv) != 4:
        sys.exit("Kullanim: mkefiboot.py <efiboot.img> <BOOTX64.EFI> <kernel.bin>")
    out_path, efi_path, krn_path = sys.argv[1], sys.argv[2], sys.argv[3]
    efi_data = open(efi_path, "rb").read()
    krn_data = open(krn_path, "rb").read()

    img = bytearray(TOTAL_SECTORS * SECTOR)
    fat = [0] * (FAT_SECTORS * SECTOR // 2)
    fat[0] = 0xFFF8
    fat[1] = 0xFFFF
    next_clus = [2]

    def clus_off(c: int) -> int:
        return (DATA_START + (c - 2)) * SECTOR

    def alloc_blob(data: bytes) -> int:
        if len(data) == 0:
            c = next_clus[0]
            next_clus[0] += 1
            fat[c] = 0xFFFF
            return c
        nclus = (len(data) + SECTOR - 1) // SECTOR
        first = next_clus[0]
        if DATA_START + (first - 2) + nclus > TOTAL_SECTORS:
            sys.exit("mkefiboot: ESP imaji doldu")
        for i in range(nclus):
            c = first + i
            fat[c] = (c + 1) if i + 1 < nclus else 0xFFFF
            chunk = data[i * SECTOR:(i + 1) * SECTOR]
            off = clus_off(c)
            img[off:off + len(chunk)] = chunk
        next_clus[0] += nclus
        return first

    # Kume 2: \EFI, Kume 3: \EFI\BOOT, Kume 4: \EFI\LUMANOV
    c_efi  = alloc_blob(b"\x00" * SECTOR)
    c_boot = alloc_blob(b"\x00" * SECTOR)
    c_lum  = alloc_blob(b"\x00" * SECTOR)

    c_bootx64 = alloc_blob(efi_data)
    c_kernel  = alloc_blob(krn_data)

    # Kok dizin
    root_off = (RSVD_SECTORS + NUM_FATS * FAT_SECTORS) * SECTOR
    root_buf = (
        dirent_83(b"LUMANOV ", b"ESP", 0x08, 0, 0) +
        dirent_83(b"EFI     ", b"   ", 0x10, c_efi, 0)
    )
    img[root_off:root_off + len(root_buf)] = root_buf

    # \EFI dizini
    efi_dir = (
        dirent_83(b".       ", b"   ", 0x10, c_efi, 0) +
        dirent_83(b"..      ", b"   ", 0x10, 0, 0) +
        dirent_83(b"BOOT    ", b"   ", 0x10, c_boot, 0) +
        dirent_83(b"LUMANOV ", b"   ", 0x10, c_lum, 0)
    )
    img[clus_off(c_efi):clus_off(c_efi) + len(efi_dir)] = efi_dir

    # \EFI\BOOT dizini
    boot_dir = (
        dirent_83(b".       ", b"   ", 0x10, c_boot, 0) +
        dirent_83(b"..      ", b"   ", 0x10, c_efi, 0) +
        dirent_83(b"BOOTX64 ", b"EFI", 0x20, c_bootx64, len(efi_data))
    )
    img[clus_off(c_boot):clus_off(c_boot) + len(boot_dir)] = boot_dir

    # \EFI\LUMANOV dizini
    lum_dir = (
        dirent_83(b".       ", b"   ", 0x10, c_lum, 0) +
        dirent_83(b"..      ", b"   ", 0x10, c_efi, 0) +
        dirent_83(b"KERNEL  ", b"BIN", 0x20, c_kernel, len(krn_data))
    )
    img[clus_off(c_lum):clus_off(c_lum) + len(lum_dir)] = lum_dir

    # FAT16 BPB (Boot Sector)
    bpb = bytearray(SECTOR)
    bpb[0:3] = b"\xEB\x3C\x90"
    bpb[3:11] = b"LUMANOV "
    struct.pack_into("<HBHBHHBHHHII", bpb, 11,
                     SECTOR,            # BytsPerSec
                     1,                 # SecPerClus
                     RSVD_SECTORS,      # RsvdSecCnt
                     NUM_FATS,          # NumFATs
                     ROOT_ENTRIES,      # RootEntCnt
                     TOTAL_SECTORS,     # TotSec16
                     0xF8,              # Media
                     FAT_SECTORS,       # FATSz16
                     32,                # SecPerTrk
                     64,                # NumHeads
                     0,                 # HiddSec
                     0)                 # TotSec32
    bpb[36] = 0x80                      # DrvNum
    bpb[38] = 0x29                      # BootSig
    struct.pack_into("<I", bpb, 39, 0x4C554D39)
    bpb[43:54] = b"LUMANOV_ESP"
    bpb[54:62] = b"FAT16   "
    bpb[510:512] = b"\x55\xAA"
    img[0:SECTOR] = bpb

    # Iki FAT tablosunu yaz
    fat_bytes = struct.pack("<%dH" % len(fat), *fat)
    for fi in range(NUM_FATS):
        foff = (RSVD_SECTORS + fi * FAT_SECTORS) * SECTOR
        img[foff:foff + len(fat_bytes)] = fat_bytes

    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(out_path, "wb") as f:
        f.write(img)
    print(f"  UEFI {out_path} (FAT16 ESP, BOOTX64.EFI: {len(efi_data)//1024} KB, KERNEL.BIN: {len(krn_data)//1024} KB)")


if __name__ == "__main__":
    main()
