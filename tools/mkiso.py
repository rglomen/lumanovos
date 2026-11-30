#!/usr/bin/env python3
"""LumanovOS ISO uretici (ISO 9660 + El Torito, emulasyonsuz onyukleme).

Kullanim: mkiso.py <cikti.iso> <lumanov.img> <surum> [ek_dosya ...]

ISO duzeni (2048 baytlik sektorler):
  0..15   sistem alani (bos)
  16      birincil birim tanimlayici (PVD)
  17      El Torito onyukleme kaydi
  18      tanimlayici dizisi sonu
  19      onyukleme katalogu
  20/21   yol tablosu (L / M)
  22      kok dizin
  23..    dosyalar: LUMANOV.IMG (tam disk imaji), OKUBENI.TXT ...

BIOS, katalogdaki girdiye gore LUMANOV.IMG'nin ilk 2 KB'ini (MBR + stage2 basi)
0x7C00'e yukler. stage1 sektor boyutunun 2048 oldugunu gorup CD kipine gecer;
imajin CD'deki yerini "boot info table"dan (MBR ofset 8..63, BPB alani) okur.
Cekirdek CD surucusu kullanmaz: stage2 sistem bolumunu RAM'e kopyalar (canli mod).
"""
import os
import struct
import sys
import time

SECTOR = 2048


def both16(v):
    return struct.pack("<H", v) + struct.pack(">H", v)


def both32(v):
    return struct.pack("<I", v) + struct.pack(">I", v)


def dirdate(t):
    g = time.gmtime(t)
    return bytes([g.tm_year - 1900, g.tm_mon, g.tm_mday, g.tm_hour, g.tm_min, g.tm_sec, 0])


def voldate(t):
    g = time.gmtime(t)
    return ("%04d%02d%02d%02d%02d%02d00" % (g.tm_year, g.tm_mon, g.tm_mday, g.tm_hour, g.tm_min, g.tm_sec)).encode() + b"\0"


def dirrec(name, lba, size, is_dir, t):
    n = len(name)
    rec = struct.pack("<BB", 0, 0) + both32(lba) + both32(size) + dirdate(t) + \
        bytes([2 if is_dir else 0, 0, 0]) + both16(1) + bytes([n]) + name
    if n % 2 == 0:
        rec += b"\0"
    return bytes([len(rec)]) + rec[1:]


def pad(s, n, fill=b" "):
    return s[:n] + fill * (n - len(s[:n]))


def main():
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    out, img_path, version = sys.argv[1], sys.argv[2], sys.argv[3]
    extras = []
    efi_path = None
    i = 4
    while i < len(sys.argv):
        if sys.argv[i] == "--efi" and i + 1 < len(sys.argv):
            efi_path = sys.argv[i + 1]
            i += 2
        else:
            extras.append(sys.argv[i])
            i += 1

    now = int(time.time())
    img = bytearray(open(img_path, "rb").read())
    if img[510:512] != b"\x55\xaa":
        sys.exit("mkiso: gecersiz disk imaji (MBR imzasi yok)")

    files = [(b"LUMANOV.IMG;1", img)]
    if efi_path:
        files.append((b"EFIBOOT.IMG;1", open(efi_path, "rb").read()))
    for e in extras:
        base = os.path.basename(e).upper()
        stem, _, ext = base.partition(".")
        name = (stem[:8] + ("." + ext[:3] if ext else ".")).encode() + b";1"
        files.append((name, open(e, "rb").read()))

    lba = 23
    layout = []
    for name, data in files:
        layout.append((name, lba, data))
        lba += (len(data) + SECTOR - 1) // SECTOR
    total = lba

    img_lba = layout[0][1]
    # boot info table (mkisofs -boot-info-table uyumlu): PVD LBA, dosya LBA, uzunluk, saglama
    csum = 0
    for i in range(64, len(img) - len(img) % 4, 4):
        csum = (csum + struct.unpack_from("<I", img, i)[0]) & 0xFFFFFFFF
    struct.pack_into("<IIII", img, 8, 16, img_lba, len(img), csum)

    iso = bytearray(total * SECTOR)

    # kok dizin
    root = dirrec(b"\0", 22, SECTOR, True, now) + dirrec(b"\1", 22, SECTOR, True, now)
    for name, l, data in layout:
        root += dirrec(name, l, len(data), False, now)
    if len(root) > SECTOR:
        sys.exit("mkiso: kok dizin bir sektoru asti")
    iso[22 * SECTOR:22 * SECTOR + len(root)] = root

    # yol tablolari (tek girdi: kok)
    pt_l = bytes([1, 0]) + struct.pack("<I", 22) + struct.pack("<H", 1) + b"\0\0"
    pt_m = bytes([1, 0]) + struct.pack(">I", 22) + struct.pack(">H", 1) + b"\0\0"
    iso[20 * SECTOR:20 * SECTOR + len(pt_l)] = pt_l
    iso[21 * SECTOR:21 * SECTOR + len(pt_m)] = pt_m

    # PVD
    volid = ("LUMANOVOS_" + version.replace(".", "_")).encode()
    pvd = bytearray(SECTOR)
    pvd[0:7] = b"\x01CD001\x01"
    pvd[8:40] = pad(b"LUMANOVOS", 32)
    pvd[40:72] = pad(volid, 32)
    pvd[80:88] = both32(total)
    pvd[120:124] = both16(1)
    pvd[124:128] = both16(1)
    pvd[128:132] = both16(SECTOR)
    pvd[132:140] = both32(len(pt_l))
    pvd[140:144] = struct.pack("<I", 20)
    pvd[148:152] = struct.pack(">I", 21)
    pvd[156:190] = dirrec(b"\0", 22, SECTOR, True, now)
    pvd[190:318] = pad(b"LUMANOVOS", 128)
    pvd[318:446] = pad(b"LUMANOVOS PROJESI", 128)
    pvd[446:574] = pad(b"LUMANOVOS MKISO.PY", 128)
    pvd[574:702] = pad(b"LUMANOVOS " + version.encode(), 128)
    pvd[702:739] = pad(b"OKUBENI.TXT;1", 37)
    pvd[739:776] = pad(b"", 37)
    pvd[776:813] = pad(b"", 37)
    pvd[813:830] = voldate(now)
    pvd[830:847] = voldate(now)
    pvd[847:864] = b"0" * 16 + b"\0"
    pvd[864:881] = voldate(now)
    pvd[881] = 1
    iso[16 * SECTOR:17 * SECTOR] = pvd

    # El Torito onyukleme kaydi
    br = bytearray(SECTOR)
    br[0:7] = b"\x00CD001\x01"
    br[7:39] = pad(b"EL TORITO SPECIFICATION", 32, b"\0")
    struct.pack_into("<I", br, 0x47, 19)
    iso[17 * SECTOR:18 * SECTOR] = br

    term = bytearray(SECTOR)
    term[0:7] = b"\xffCD001\x01"
    iso[18 * SECTOR:19 * SECTOR] = term

    # onyukleme katalogu: BIOS dogrulama + BIOS varsayilan + (varsa) UEFI 0xEF bolumu
    val = bytearray(32)
    val[0] = 1
    val[4:28] = pad(b"LUMANOVOS", 24, b"\0")
    val[30] = 0x55
    val[31] = 0xAA
    s = sum(struct.unpack("<16H", bytes(val))) & 0xFFFF
    struct.pack_into("<H", val, 28, (0x10000 - s) & 0xFFFF)
    ent = struct.pack("<BBHBBHI", 0x88, 0, 0, 0, 0, 4, img_lba) + b"\0" * 20
    cat = bytearray(bytes(val) + ent)

    if efi_path:
        efi_lba, efi_data = next((l, d) for nm, l, d in layout if nm == b"EFIBOOT.IMG;1")
        efi_sect512 = min(len(efi_data) // 512, 0xFFFF)
        sec_hdr = struct.pack("<BBH", 0x91, 0xEF, 1) + pad(b"LUMANOVOS_UEFI", 28, b"\0")
        sec_ent = struct.pack("<BBHBBHI", 0x88, 0, 0, 0, 0, efi_sect512, efi_lba) + b"\0" * 20
        cat += sec_hdr + sec_ent

    iso[19 * SECTOR:19 * SECTOR + len(cat)] = cat

    for name, l, data in layout:
        d = img if name == b"LUMANOV.IMG;1" else data
        iso[l * SECTOR:l * SECTOR + len(d)] = d

    with open(out, "wb") as f:
        f.write(iso)
    print("  ISO  %s (%d MB, imaj CD sektoru %d)" % (out, len(iso) >> 20, img_lba))


if __name__ == "__main__":
    main()
