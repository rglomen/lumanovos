"""ISO 9660 + Rock Ridge + El Torito (BIOS + UEFI) yazici - LumanovOS Linux tabani ISO'su.

Kullanim (hazirla.py icinden): iso_yaz(cikti, kok_dizin, bios_cd, uefi_cd, hdd_header, etiket)

  - Rock Ridge (SP/PX/NM): Linux ve Limine dosya adlarini oldugu gibi gorur
    (libX11.so.6 gibi buyuk-kucuk harfli adlar, calistirma izinleri)
  - El Torito: 1) BIOS, emulasyonsuz, limine-bios-cd.bin (boot info table yamali)
               2) UEFI (platform 0xEF), limine-uefi-cd.bin FAT imaji
  - Melez (hybrid): ilk 32 KB'ta Limine BIOS kodu + MBR'de UEFI icin 0xEF bolumu;
    imaj USB bellege dd ile yazildiginda da BIOS/UEFI acilir.
"""
import os
import struct
import time

from limine import bios_install

S = 2048


def b16(v):
    return struct.pack("<H", v) + struct.pack(">H", v)


def b32(v):
    return struct.pack("<I", v) + struct.pack(">I", v)


def ddate(t):
    g = time.gmtime(t)
    return bytes([g.tm_year - 1900, g.tm_mon, g.tm_mday, g.tm_hour, g.tm_min, g.tm_sec, 0])


def vdate(t):
    g = time.gmtime(t)
    return ("%04d%02d%02d%02d%02d%02d00" % (g.tm_year, g.tm_mon, g.tm_mday, g.tm_hour, g.tm_min, g.tm_sec)).encode() + b"\0"


def iso_name(name, is_dir, used):
    """ISO 9660 adi (d-karakterleri, buyuk harf); asil ad Rock Ridge NM'de"""
    base = "".join(c if c.isalnum() and c.isascii() else "_" for c in name.upper())
    if not is_dir and "." in name:
        stem, ext = name.upper().rsplit(".", 1)
        stem = "".join(c if c.isalnum() and c.isascii() else "_" for c in stem)[:24] or "_"
        ext = "".join(c if c.isalnum() and c.isascii() else "_" for c in ext)[:6]
        base = stem + "." + ext
    else:
        base = base[:30] or "_"
    cand, k = base, 1
    while cand in used:
        suf = "_%d" % k
        if not is_dir and "." in base:
            st, ex = base.rsplit(".", 1)
            cand = st[:24 - len(suf)] + suf + "." + ex
        else:
            cand = base[:30 - len(suf)] + suf
        k += 1
    used.add(cand)
    return cand + ("" if is_dir else ";1")


class Node:
    def __init__(self, name, path, is_dir, parent=None):
        self.name, self.path, self.is_dir, self.parent = name, path, is_dir, parent
        self.children = []
        self.iso = ""
        self.lba = 0
        self.size = 0
        self.mode = 0o755 if is_dir else 0o644
        self.ino = 0


def susp(node, special=None, root_dot=False):
    """Rock Ridge sistem kullanim alani"""
    out = b""
    if root_dot:
        out += b"SP" + bytes([7, 1, 0xBE, 0xEF, 0])
    mode = (0o040000 if node.is_dir else 0o100000) | node.mode
    out += b"PX" + bytes([44, 1]) + b32(mode) + b32(2 if node.is_dir else 1) + b32(0) + b32(0) + b32(node.ino)
    if special is None:
        nm = node.name.encode()
        out += b"NM" + bytes([5 + len(nm), 1, 0]) + nm
    return out


def dirrec(node, name_bytes, t, su=b""):
    n = len(name_bytes)
    rec = bytes([0, 0]) + b32(node.lba) + b32(node.size) + ddate(t) + bytes([2 if node.is_dir else 0, 0, 0]) + \
        b16(1) + bytes([n]) + name_bytes
    if n % 2 == 0:
        rec += b"\0"
    rec += su
    if len(rec) % 2:
        rec += b"\0"
    assert len(rec) <= 255, node.path
    return bytes([len(rec)]) + rec[1:]


def iso_yaz(out, root_dir, bios_cd, uefi_cd, hdd_header, label="LUMANOVOS"):
    t = int(time.time())
    root = Node("", root_dir, True)
    ino = [1]

    def build(n):
        used = set()
        for nm in sorted(os.listdir(n.path)):
            if nm == ".DS_Store":
                continue
            p = os.path.join(n.path, nm)
            c = Node(nm, p, os.path.isdir(p), n)
            c.iso = iso_name(nm, c.is_dir, used)
            ino[0] += 1
            c.ino = ino[0]
            if not c.is_dir:
                c.size = os.path.getsize(p)
                c.mode = 0o755 if os.access(p, os.X_OK) else 0o644
            n.children.append(c)
            if c.is_dir:
                build(c)
    build(root)

    # dizinler BFS sirasinda (yol tablosu da bu sirayla)
    dirs, q = [], [root]
    while q:
        d = q.pop(0)
        dirs.append(d)
        q.extend(c for c in d.children if c.is_dir)
    for i, d in enumerate(dirs):
        d.num = i + 1

    def dir_records(d):
        recs = [dirrec(d, b"\0", t, susp(d, ".", root_dot=d is root)),
                dirrec(d.parent or d, b"\1", t, susp(d.parent or d, ".."))]
        for c in d.children:
            recs.append(dirrec(c, c.iso.encode(), t, susp(c)))
        return recs

    def dir_size(d):
        size, used = 0, 0
        for r in dir_records(d):
            if used + len(r) > S:
                size += S
                used = 0
            used += len(r)
        return size + S

    # yerlesim
    lba = 16 + 3 + 1                                          # PVD, onyukleme kaydi, son; katalog
    cat_lba = 19

    def ptable(be):
        out = b""
        for d in dirs:
            nm = d.iso.encode() if d is not root else b"\0"
            par = d.parent.num if d.parent else 1
            ent = bytes([len(nm), 0]) + (struct.pack(">I", d.lba) if be else struct.pack("<I", d.lba)) + \
                (struct.pack(">H", par) if be else struct.pack("<H", par)) + nm
            if len(nm) % 2:
                ent += b"\0"
            out += ent
        return out
    pt_size = len(ptable(False))
    pt_sectors = (pt_size + S - 1) // S
    ptl_lba = lba
    ptm_lba = lba + pt_sectors
    lba += 2 * pt_sectors
    for d in dirs:
        d.size = dir_size(d)
    for d in dirs:
        d.lba = lba
        lba += d.size // S
    files = []

    def collect(d):
        for c in d.children:
            if c.is_dir:
                collect(c)
            else:
                files.append(c)
    collect(root)
    for f in files:
        f.lba = lba
        lba += max(1, (f.size + S - 1) // S)
    total = lba

    def find(rel):
        n = root
        for part in rel.strip("/").split("/"):
            n = next(c for c in n.children if c.name == part)
        return n
    bios = find(bios_cd)
    uefi = find(uefi_cd)

    img = bytearray(total * S)
    # dizin icerikleri (boyutlar artik belli: lba'lar dogru)
    for d in dirs:
        pos = d.lba * S
        used = 0
        for r in dir_records(d):
            if used + len(r) > S:
                pos += S - used
                used = 0
            img[pos:pos + len(r)] = r
            pos += len(r)
            used += len(r)
    for f in files:
        with open(f.path, "rb") as fh:
            img[f.lba * S:f.lba * S + f.size] = fh.read()
    img[ptl_lba * S:ptl_lba * S + pt_size] = ptable(False)
    img[ptm_lba * S:ptm_lba * S + pt_size] = ptable(True)

    # birincil birim tanimlayici
    rootrec = dirrec(root, b"\0", t, b"")
    pvd = bytearray(S)
    pvd[0:8] = b"\x01CD001\x01\x00"
    pvd[8:40] = b" " * 32
    pvd[40:72] = label.encode().ljust(32)
    pvd[80:88] = b32(total)
    pvd[120:124] = b16(1)
    pvd[124:128] = b16(1)
    pvd[128:132] = b16(S)
    pvd[132:140] = b32(pt_size)
    pvd[140:144] = struct.pack("<I", ptl_lba)
    pvd[148:152] = struct.pack(">I", ptm_lba)
    pvd[156:156 + len(rootrec)] = rootrec
    for off, ln in ((190, 128), (318, 128), (446, 128), (574, 128), (702, 37), (739, 37), (776, 37)):
        pvd[off:off + ln] = b" " * ln
    pvd[318:318 + 9] = b"LUMANOVOS"
    pvd[813:830] = vdate(t)
    pvd[830:847] = vdate(t)
    pvd[847:864] = b"0" * 16 + b"\0"
    pvd[864:881] = b"0" * 16 + b"\0"
    pvd[881] = 1
    img[16 * S:17 * S] = pvd
    # El Torito onyukleme kaydi
    br = bytearray(S)
    br[0:7] = b"\x00CD001\x01"
    br[7:39] = b"EL TORITO SPECIFICATION".ljust(32, b"\0")
    br[71:75] = struct.pack("<I", cat_lba)
    img[17 * S:18 * S] = br
    img[18 * S:18 * S + 7] = b"\xffCD001\x01"
    # katalog: dogrulama girdisi + BIOS varsayilan + UEFI bolumu
    val = bytearray(32)
    val[0] = 1
    val[4:28] = b"LumanovOS".ljust(24, b"\0")
    val[30:32] = b"\x55\xaa"
    csum = (-sum(struct.unpack("<16H", bytes(val)))) & 0xFFFF
    val[28:30] = struct.pack("<H", csum)
    ent_bios = struct.pack("<BBHBBHI", 0x88, 0, 0, 0, 0, 4, bios.lba) + bytes(20)
    sec_hdr = struct.pack("<BBH", 0x91, 0xEF, 1) + bytes(28)
    efi_sectors = (uefi.size + 511) // 512
    ent_efi = struct.pack("<BBHBBHI", 0x88, 0, 0, 0, 0, efi_sectors if efi_sectors < 65536 else 0, uefi.lba) + bytes(20)
    img[cat_lba * S:cat_lba * S + 128] = bytes(val) + ent_bios + sec_hdr + ent_efi
    # boot info table (limine-bios-cd.bin, ofset 8): PVD, dosya LBA, uzunluk, saglama
    bpos = bios.lba * S
    data = img[bpos:bpos + bios.size]
    ck = sum(struct.unpack("<%dI" % ((len(data) - 64) // 4), bytes(data[64:64 + (len(data) - 64) // 4 * 4]))) & 0xFFFFFFFF
    img[bpos + 8:bpos + 24] = struct.pack("<IIII", 16, bios.lba, bios.size, ck)
    # melez MBR: 1. bolum UEFI (0xEF) imaji; Limine BIOS kodu ilk 32 KB'ta
    total512 = total * 4
    part = struct.pack("<B3sB3sII", 0x80, b"\xfe\xff\xff", 0xEF, b"\xfe\xff\xff", uefi.lba * 4, efi_sectors)
    img[446:462] = part
    img[510:512] = b"\x55\xaa"
    used = bios_install(img, hdd_header)
    assert used <= 32768, "Limine BIOS kodu sistem alanina sigmiyor"
    with open(out, "wb") as f:
        f.write(img)
    return total * S
