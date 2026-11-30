#!/usr/bin/env python3
"""LumFS disk imaji olusturucu (host tarafi).

Kullanim: mkfs.py <cikti.img> <boyut_MB> <bin_dizini> <rootfs_dizini>

Duzen kernel/lumfs.c ile birebir aynidir:
  [0] superblock | ref tablosu (u16/blok) | inode tablosu (128 B) | veri
"""
import os
import struct
import sys
import time

BS = 4096
NDIRECT = 12
PER = BS // 4
INODE_SIZE = 128
INODE_COUNT = 4096
FT_FILE, FT_DIR = 1, 2
NAME_MAX = 57

SUPER_FMT = "<8s12I32sI"
INODE_FMT = "<HHIQQQ12IIIHH36x"
DIRENT_FMT = "<IBB58s"
assert struct.calcsize(INODE_FMT) == INODE_SIZE
assert struct.calcsize(DIRENT_FMT) == 64


class LumFS:
    def __init__(self, size_mb, label):
        self.label = label
        self.total = size_mb * 1024 * 1024 // BS
        self.ref_blocks = (self.total * 2 + BS - 1) // BS
        self.inode_blocks = INODE_COUNT * INODE_SIZE // BS
        self.ref_start = 1
        self.inode_start = self.ref_start + self.ref_blocks
        self.data_start = self.inode_start + self.inode_blocks
        self.img = bytearray(self.total * BS)
        self.refs = [0] * self.total
        for b in range(self.data_start):
            self.refs[b] = 0xFFFF
        self.next_blk = self.data_start
        self.inodes = {}
        self.dirs = {}
        self.next_ino = 1
        self.now = int(time.time())
        self.root = self.new_inode(FT_DIR)
        self.dirs[self.root] = []

    def alloc(self):
        b = self.next_blk
        if b >= self.total:
            sys.exit("mkfs: disk dolu")
        self.next_blk += 1
        self.refs[b] = 1
        return b

    def new_inode(self, typ):
        ino = self.next_ino
        if ino >= INODE_COUNT:
            sys.exit("mkfs: inode kalmadi")
        self.next_ino += 1
        self.inodes[ino] = {"type": typ, "size": 0, "direct": [0] * NDIRECT, "ind": 0, "dind": 0,
                            "uid": 0, "mode": 0o755 if typ == FT_DIR else 0o644}
        return ino

    def write_table(self, entries):
        b = self.alloc()
        tbl = entries + [0] * (PER - len(entries))
        self.img[b * BS:(b + 1) * BS] = struct.pack("<%dI" % PER, *tbl)
        return b

    def set_data(self, ino, data):
        blocks = []
        for off in range(0, len(data), BS):
            b = self.alloc()
            chunk = data[off:off + BS]
            self.img[b * BS:b * BS + len(chunk)] = chunk
            blocks.append(b)
        node = self.inodes[ino]
        node["size"] = len(data)
        for i, b in enumerate(blocks[:NDIRECT]):
            node["direct"][i] = b
        rest = blocks[NDIRECT:]
        if rest:
            node["ind"] = self.write_table(rest[:PER])
            rest = rest[PER:]
        if rest:
            l1 = []
            while rest:
                l1.append(self.write_table(rest[:PER]))
                rest = rest[PER:]
            if len(l1) > PER:
                sys.exit("mkfs: dosya cok buyuk")
            node["dind"] = self.write_table(l1)

    def lookup_dir(self, path, create=True):
        cur = self.root
        for comp in [c for c in path.split("/") if c]:
            found = [e for e in self.dirs[cur] if e[0] == comp]
            if found:
                cur = found[0][1]
                if cur not in self.dirs:
                    sys.exit("mkfs: %s bir dizin degil" % path)
            elif create:
                ino = self.new_inode(FT_DIR)
                self.dirs[ino] = []
                self.dirs[cur].append((comp, ino, FT_DIR))
                cur = ino
            else:
                sys.exit("mkfs: %s yok" % path)
        return cur

    def add_file(self, path, data):
        parent, name = os.path.split(path)
        if len(name) > NAME_MAX:
            sys.exit("mkfs: isim cok uzun: " + name)
        d = self.lookup_dir(parent)
        ino = self.new_inode(FT_FILE)
        self.set_data(ino, data)
        self.dirs[d].append((name, ino, FT_FILE))
        return ino

    def chown(self, path, uid, mode, recursive=False):
        """sahip/izin: dizinler icin recursive"""
        if path == "/":
            ino = self.root
        else:
            parent, name = os.path.split(path.rstrip("/"))
            d = self.lookup_dir(parent, create=False)
            ino = [e[1] for e in self.dirs[d] if e[0] == name][0]
        self.inodes[ino]["uid"] = uid
        if mode is not None:
            self.inodes[ino]["mode"] = mode
        if recursive and ino in self.dirs:
            for name, child, typ in self.dirs[ino]:
                self.chown(path.rstrip("/") + "/" + name, uid,
                           None if mode is None else (mode if typ == FT_DIR else mode & 0o666), True)

    def finish(self, out):
        for ino, entries in self.dirs.items():
            data = b"".join(struct.pack(DIRENT_FMT, e[1], e[2], len(e[0]), e[0].encode())
                            for e in entries)
            self.set_data(ino, data)
        for ino, n in self.inodes.items():
            raw = struct.pack(INODE_FMT, n["type"], 0, 1, n["size"], self.now, self.now,
                              *n["direct"], n["ind"], n["dind"], n["uid"], n["mode"])
            off = self.inode_start * BS + ino * INODE_SIZE
            self.img[off:off + INODE_SIZE] = raw
        refs = struct.pack("<%dH" % self.total, *self.refs)
        self.img[self.ref_start * BS:self.ref_start * BS + len(refs)] = refs
        free_blocks = sum(1 for b in range(self.data_start, self.total) if self.refs[b] == 0)
        free_inodes = INODE_COUNT - self.next_ino
        sb = struct.pack(SUPER_FMT, b"LUMFS01\0", 1, BS, self.total, self.ref_start,
                         self.ref_blocks, self.inode_start, self.inode_blocks, INODE_COUNT,
                         self.data_start, self.root, free_blocks, free_inodes,
                         self.label.encode(),
                         max(b for b in range(self.total) if self.refs[b]) + 1)
        self.img[0:len(sb)] = sb
        with open(out, "wb") as f:
            f.write(self.img)
        used = self.next_blk - self.data_start
        print("  MKFS %s: %d dosya/dizin, %d KB veri, %d blok bos" %
              (out, self.next_ino - 1, used * 4, free_blocks))


def make_bmp(w, h, fn):
    row_pad = (4 - (w * 3) % 4) % 4
    stride = w * 3 + row_pad
    pix = bytearray(stride * h)
    for y in range(h):
        sy = h - 1 - y
        off = sy * stride
        for x in range(w):
            r, g, b = fn(x, y, w, h)
            pix[off + x * 3:off + x * 3 + 3] = bytes((b, g, r))
    hdr = struct.pack("<2sIHHI", b"BM", 54 + len(pix), 0, 0, 54)
    dib = struct.pack("<IiiHHIIiiII", 40, w, h, 1, 24, 0, len(pix), 2835, 2835, 0, 0)
    return hdr + dib + bytes(pix)


def sunset_px(x, y, w, h):
    t = y / max(1, h - 1)
    r = int(24 + 225 * t)
    g = int(28 + 110 * t * (1.3 - 0.5 * t))
    b = int(82 + 90 * (1.0 - t))
    dx, dy = x - w * 0.68, y - h * 0.42
    if dx * dx + dy * dy < (h * 0.16) ** 2:
        r, g, b = 255, 224, 150
    ridge = h * 0.68 + 14 * ((x * 7 % 41) / 41.0 - 0.5)
    if y > ridge:
        r, g, b = r // 4, g // 4, b // 3
    return max(0, min(255, r)), max(0, min(255, g)), max(0, min(255, b))


def aurora_px(x, y, w, h):
    import math
    t = y / max(1, h - 1)
    wave = math.sin(x * 0.045) * 22 + math.cos(x * 0.02) * 14
    band = abs(y - (h * 0.38 + wave))
    glow = max(0.0, 1.0 - band / (h * 0.24))
    r = int(8 + 65 * glow * (x / w))
    g = int(16 + 215 * glow)
    b = int(38 + 165 * glow + 40 * (1.0 - t))
    if y > h * 0.78:
        r, g, b = 10, 18, 28
    return max(0, min(255, r)), max(0, min(255, g)), max(0, min(255, b))


def make_png(w, h, fn):
    import zlib
    raw = bytearray()
    for y in range(h):
        raw.append(1)  # Sub filter (filtre 1 test edilsin!)
        pr = 0
        pg = 0
        pb = 0
        for x in range(w):
            r, g, b = fn(x, y, w, h)
            raw.extend(((r - pr) & 0xFF, (g - pg) & 0xFF, (b - pb) & 0xFF))
            pr, pg, pb = r, g, b

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    idat = zlib.compress(bytes(raw), 6)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", idat) + chunk(b"IEND", b"")


def encode_qoi_pixels(pixels):
    index = [(0, 0, 0)] * 64
    pr, pg, pb = 0, 0, 0
    run = 0
    out = bytearray()
    n = len(pixels)
    for i, (r, g, b) in enumerate(pixels):
        if r == pr and g == pg and b == pb:
            run += 1
            if run == 62 or i == n - 1:
                out.append(0xC0 | (run - 1))
                run = 0
        else:
            if run > 0:
                out.append(0xC0 | (run - 1))
                run = 0
            hidx = (r * 3 + g * 5 + b * 7 + 255 * 11) & 63
            if index[hidx] == (r, g, b):
                out.append(hidx)
            else:
                index[hidx] = (r, g, b)
                dr = ((r - pr + 128) % 256) - 128
                dg = ((g - pg + 128) % 256) - 128
                db = ((b - pb + 128) % 256) - 128
                dg_r = dr - dg
                dg_b = db - dg
                if -2 <= dr <= 1 and -2 <= dg <= 1 and -2 <= db <= 1:
                    out.append(0x40 | ((dr + 2) << 4) | ((dg + 2) << 2) | (db + 2))
                elif -32 <= dg <= 31 and -8 <= dg_r <= 7 and -8 <= dg_b <= 7:
                    out.append(0x80 | (dg + 32))
                    out.append(((dg_r + 8) << 4) | (dg_b + 8))
                else:
                    out.extend((0xFE, r, g, b))
            pr, pg, pb = r, g, b
    return bytes(out)


def make_qoi(w, h, fn):
    px = [fn(x, y, w, h) for y in range(h) for x in range(w)]
    hdr = struct.pack(">4sIIBB", b"qoif", w, h, 3, 0)
    return hdr + encode_qoi_pixels(px) + b"\x00\x00\x00\x00\x00\x00\x00\x01"


def geo_px(x, y, w, h):
    import math
    cx, cy = w * 0.5, h * 0.5
    dx, dy = x - cx, y - cy
    dist = math.hypot(dx, dy)
    ang = math.atan2(dy, dx)
    ring = int(dist / 12 + ang * 3 / math.pi) & 1
    if dist < h * 0.36:
        return (245, 190, 55) if ring else (45, 125, 235)
    t = x / max(1, w - 1)
    return int(22 + 50 * t), int(28 + 30 * (1 - t)), int(54 + 60 * t)


def make_lmv1(w, h, fps, nframes, key_int, frame_fn):
    bw, bh = (w + 7) // 8, (h + 7) // 8
    prev = None
    frames_bin = []
    ftypes = []
    for fi in range(nframes):
        cur = frame_fn(fi, w, h)
        if fi % key_int == 0 or prev is None:
            frames_bin.append(encode_qoi_pixels(cur))
            ftypes.append(0)
        else:
            pbuf = bytearray()
            skip = 0
            for by_i in range(bh):
                for bx_i in range(bw):
                    blk = []
                    same = True
                    flat = True
                    first_c = None
                    for dy in range(8):
                        yy = by_i * 8 + dy
                        for dx in range(8):
                            xx = bx_i * 8 + dx
                            if xx < w and yy < h:
                                c = cur[yy * w + xx]
                                pc = prev[yy * w + xx]
                                if c != pc:
                                    same = False
                            else:
                                c = (0, 0, 0)
                            if first_c is None:
                                first_c = c
                            elif c != first_c:
                                flat = False
                            blk.append(c)
                    if same:
                        skip += 1
                        if skip == 128:
                            pbuf.append(127)
                            skip = 0
                    else:
                        if skip > 0:
                            pbuf.append(skip - 1)
                            skip = 0
                        if flat:
                            pbuf.extend((0x80, first_c[0], first_c[1], first_c[2]))
                        else:
                            qb = encode_qoi_pixels(blk)
                            pbuf.append(0x81)
                            pbuf.extend(struct.pack("<H", len(qb)))
                            pbuf.extend(qb)
            if skip > 0:
                pbuf.append(skip - 1)
            frames_bin.append(bytes(pbuf))
            ftypes.append(1)
        prev = cur

    hdr_sz = 16 + 5 * nframes
    out = bytearray(struct.pack("<4sHHHHI", b"LMV1", w, h, fps, key_int, nframes))
    cur_off = hdr_sz
    for i in range(nframes):
        out.extend(struct.pack("<IB", cur_off, ftypes[i]))
        cur_off += len(frames_bin[i])
    for fb in frames_bin:
        out.extend(fb)
    return bytes(out)


def solar_video_frame(fi, w, h):
    import math
    buf = [(8, 10, 24)] * (w * h)
    # sabit yildizlar
    seed = 9001
    for _ in range(90):
        seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF
        sx = (seed >> 8) % w
        seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF
        sy = (seed >> 8) % h
        buf[sy * w + sx] = (190, 200, 225)

    cx, cy = w // 2, h // 2
    # yorunge cemberleri
    for r_orb in (38, 66):
        for deg in range(0, 360, 4):
            rad = deg * math.pi / 180.0
            ox = int(cx + r_orb * math.cos(rad) * 1.35)
            oy = int(cy + r_orb * math.sin(rad) * 0.75)
            if 0 <= ox < w and 0 <= oy < h:
                buf[oy * w + ox] = (34, 42, 72)

    def draw_disc(px_x, px_y, rad, col, glow_col=None):
        gr = rad + (8 if glow_col else 0)
        for yy in range(max(0, px_y - gr), min(h, px_y + gr + 1)):
            for xx in range(max(0, px_x - gr), min(w, px_x + gr + 1)):
                d2 = (xx - px_x) ** 2 + (yy - px_y) ** 2
                if d2 <= rad * rad:
                    buf[yy * w + xx] = col
                elif glow_col and d2 <= gr * gr:
                    buf[yy * w + xx] = glow_col

    # gunes
    draw_disc(cx, cy, 18, (255, 215, 70), (95, 65, 25))
    # ic gezegen (mavi)
    a1 = fi * 2 * math.pi / 36.0
    p1x, p1y = int(cx + 38 * math.cos(a1) * 1.35), int(cy + 38 * math.sin(a1) * 0.75)
    draw_disc(p1x, p1y, 7, (65, 175, 255))
    # uydusu
    m1x, m1y = int(p1x + 13 * math.cos(a1 * 3)), int(p1y + 10 * math.sin(a1 * 3))
    draw_disc(m1x, m1y, 3, (220, 225, 235))
    # dis halkali gezegen (turuncu)
    a2 = fi * 2 * math.pi / 72.0 + 1.1
    p2x, p2y = int(cx + 66 * math.cos(a2) * 1.35), int(cy + 66 * math.sin(a2) * 0.75)
    for rx in range(-15, 16):
        xx = p2x + rx
        yy = p2y + rx // 4
        if 0 <= xx < w and 0 <= yy < h:
            buf[yy * w + xx] = (210, 180, 130)
    draw_disc(p2x, p2y, 9, (240, 125, 65))
    return buf


def eq_video_frame(fi, w, h):
    import math
    buf = [(14, 16, 28)] * (w * h)
    nbars = 16
    bw = (w - 32) // nbars
    for bi in range(nbars):
        v = 0.45 + 0.42 * math.sin(fi * 0.22 + bi * 0.55) * math.cos(fi * 0.11 - bi * 0.3)
        bh_px = int(max(8, min(h - 28, v * (h - 24))))
        x0 = 16 + bi * bw
        col = (int(40 + 190 * bi / nbars), int(225 - 110 * bi / nbars), 245)
        for yy in range(h - 14 - bh_px, h - 14):
            if (h - 14 - yy) % 6 == 0:
                continue
            row_off = yy * w
            for xx in range(x0 + 2, x0 + bw - 2):
                buf[row_off + xx] = col
    return buf


# ---- Baseline JPEG, ICO, WAV ve ISO BMFF MP4 (MJPEG + PCM) ureticileri ----
_JZZ = [
     0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
]
_DC_L_BITS = bytes([0,1,5,1,1,1,1,1,1,0,0,0,0,0,0,0])
_DC_L_VALS = bytes(range(12))
_AC_L_BITS = bytes([0,2,1,3,3,2,4,3,5,5,4,4,0,0,1,0x7d])
_AC_L_VALS = bytes([
    0x01,0x02,0x03,0x00,0x04,0x11,0x05,0x12,0x21,0x31,0x41,0x06,0x13,0x51,0x61,0x07,
    0x22,0x71,0x14,0x32,0x81,0x91,0xa1,0x08,0x23,0x42,0xb1,0xc1,0x15,0x52,0xd1,0xf0,
    0x24,0x33,0x62,0x72,0x82,0x09,0x0a,0x16,0x17,0x18,0x19,0x1a,0x25,0x26,0x27,0x28,
    0x29,0x2a,0x34,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,0x49,
    0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,0x69,
    0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x83,0x84,0x85,0x86,0x87,0x88,0x89,
    0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,0xa6,0xa7,
    0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,0xc4,0xc5,
    0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xe1,0xe2,
    0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf1,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,
    0xf9,0xfa,
])


def _huff_enc_table(bits16, vals):
    tbl = {}
    code = 0
    idx = 0
    for length in range(1, 17):
        for _ in range(bits16[length - 1]):
            tbl[vals[idx]] = (code, length)
            idx += 1
            code += 1
        code <<= 1
    return tbl


_DC_ENC = _huff_enc_table(_DC_L_BITS, _DC_L_VALS)
_AC_ENC = _huff_enc_table(_AC_L_BITS, _AC_L_VALS)


def make_jpeg(w, h, pixels):
    import math
    cos_t = [[math.cos((2 * x + 1) * u * math.pi / 16.0) * (1.0 / math.sqrt(2.0) if u == 0 else 1.0)
              for x in range(8)] for u in range(8)]
    qt = [max(1, min(255, int(v))) for v in [
        10, 7, 6, 10, 14, 24, 31, 37,
         7, 7, 8, 11, 16, 35, 36, 33,
         8, 8,10, 14, 24, 34, 41, 34,
         8,10,13, 17, 31, 52, 48, 37,
        11,13,22, 34, 41, 65, 62, 46,
        14,21,33, 38, 49, 62, 68, 55,
        29,38,47, 52, 62, 73, 72, 61,
        43,55,57, 59, 67, 60, 62, 59,
    ]]
    qt_zig = [qt[_JZZ[k]] for k in range(64)]

    bb = 0
    bc = 0
    scan = bytearray()

    def put_bits(val, nbits):
        nonlocal bb, bc
        bb = (bb << nbits) | (val & ((1 << nbits) - 1))
        bc += nbits
        while bc >= 8:
            bc -= 8
            b = (bb >> bc) & 0xFF
            scan.append(b)
            if b == 0xFF:
                scan.append(0x00)

    def mag_bits(v):
        if v == 0:
            return 0, 0
        av = abs(v)
        nb = av.bit_length()
        return nb, (v if v > 0 else v + (1 << nb) - 1)

    dc_pred = [0, 0, 0]
    for by in range(0, h, 8):
        for bx in range(0, w, 8):
            planes = [[0.0] * 64 for _ in range(3)]
            for dy in range(8):
                yy = min(h - 1, by + dy)
                for dx in range(8):
                    xx = min(w - 1, bx + dx)
                    r, g, b = pixels[yy * w + xx]
                    yv  =  0.299 * r + 0.587 * g + 0.114 * b - 128.0
                    cbv = -0.168736 * r - 0.331264 * g + 0.5 * b
                    crv =  0.5 * r - 0.418688 * g - 0.081312 * b
                    planes[0][dy * 8 + dx] = yv
                    planes[1][dy * 8 + dx] = cbv
                    planes[2][dy * 8 + dx] = crv

            for ci in range(3):
                blk = planes[ci]
                tmp = [0.0] * 64
                for y0 in range(8):
                    for u in range(8):
                        tmp[y0 * 8 + u] = sum(blk[y0 * 8 + x0] * cos_t[u][x0] for x0 in range(8))
                dct = [0] * 64
                for v in range(8):
                    for u in range(8):
                        val = 0.25 * sum(tmp[y0 * 8 + u] * cos_t[v][y0] for y0 in range(8))
                        dct[v * 8 + u] = int(round(val))
                zz = [int(round(dct[_JZZ[k]] / qt_zig[k])) for k in range(64)]

                diff = zz[0] - dc_pred[ci]
                dc_pred[ci] = zz[0]
                ssss, mval = mag_bits(diff)
                hc, hl = _DC_ENC[ssss]
                put_bits(hc, hl)
                if ssss:
                    put_bits(mval, ssss)

                zrun = 0
                for k in range(1, 64):
                    if zz[k] == 0:
                        zrun += 1
                    else:
                        while zrun >= 16:
                            hc, hl = _AC_ENC[0xF0]
                            put_bits(hc, hl)
                            zrun -= 16
                        ssss, mval = mag_bits(zz[k])
                        hc, hl = _AC_ENC[(zrun << 4) | ssss]
                        put_bits(hc, hl)
                        put_bits(mval, ssss)
                        zrun = 0
                if zrun > 0:
                    hc, hl = _AC_ENC[0x00]
                    put_bits(hc, hl)

    if bc > 0:
        put_bits((1 << (8 - bc)) - 1, 8 - bc)

    def mkr(code, payload=b""):
        return bytes([0xFF, code]) + (struct.pack(">H", len(payload) + 2) + payload if payload else b"")

    out = bytearray(b"\xFF\xD8")
    out += mkr(0xE0, b"JFIF\x00\x01\x01\x00\x00\x01\x00\x01\x00\x00")
    out += mkr(0xDB, bytes([0]) + bytes(qt_zig))
    out += mkr(0xC0, struct.pack(">BHHB", 8, h, w, 3) + b"\x01\x11\x00\x02\x11\x00\x03\x11\x00")
    out += mkr(0xC4, bytes([0x00]) + _DC_L_BITS + _DC_L_VALS + bytes([0x10]) + _AC_L_BITS + _AC_L_VALS)
    out += mkr(0xDA, b"\x03\x01\x00\x02\x00\x03\x00\x00\x3F\x00") + scan + b"\xFF\xD9"
    return bytes(out)


def cappadocia_px(x, y, w, h):
    import math
    t = y / max(1, h - 1)
    r = int(42 + 205 * (t ** 0.85))
    g = int(58 + 132 * t)
    b = int(128 + 65 * (1.0 - t))
    # Sicak hava balonlari
    for bx, by, rad, col in ((w * 0.28, h * 0.30, 22, (235, 75, 60)),
                             (w * 0.64, h * 0.22, 16, (60, 165, 240)),
                             (w * 0.48, h * 0.40, 12, (250, 185, 45))):
        dx, dy = x - bx, (y - by) * 0.88
        if dx * dx + dy * dy < rad * rad:
            stripe = (int((x - bx + rad) / 6) & 1)
            r, g, b = col if stripe else (248, 240, 225)
    hill = h * 0.72 + 12 * math.sin(x * 0.05) + 7 * math.cos(x * 0.13)
    if y > hill:
        r, g, b = int(135 - 35 * t), int(92 - 25 * t), int(68 - 15 * t)
    return max(0, min(255, r)), max(0, min(255, g)), max(0, min(255, b))


def make_ico():
    w, h = 64, 64
    xor_buf = bytearray(w * h * 4)
    and_stride = ((w + 31) // 32) * 4
    and_buf = bytearray(and_stride * h)
    cx, cy = (w - 1) / 2.0, (h - 1) / 2.0
    for y in range(h):
        sy = h - 1 - y
        for x in range(w):
            dx, dy = abs(x - cx), abs(y - cy)
            # Squircle maskesi
            inside = max(dx - 18, 0) ** 2 + max(dy - 18, 0) ** 2 <= 12 ** 2 and dx <= 30 and dy <= 30
            if not inside:
                and_buf[sy * and_stride + (x >> 3)] |= (1 << (7 - (x & 7)))
                continue
            t = y / (h - 1)
            r, g, b = int(30 + 35 * t), int(115 + 75 * (1 - t)), int(245)
            # Beyaz 'L' amblemi
            if (20 <= x <= 27 and 16 <= y <= 47) or (20 <= x <= 44 and 40 <= y <= 47):
                r, g, b = 255, 255, 255
            off = (sy * w + x) * 4
            xor_buf[off:off + 4] = bytes((b, g, r, 255))
    dib = struct.pack("<IiiHHIIiiII", 40, w, h * 2, 1, 32, 0, len(xor_buf) + len(and_buf), 0, 0, 0, 0)
    payload = dib + bytes(xor_buf) + bytes(and_buf)
    icondir = struct.pack("<HHH", 0, 1, 1)
    entry = struct.pack("<BBBBHHII", w, h, 0, 0, 1, 32, len(payload), 22)
    return icondir + entry + payload


def synth_melody_pcm(rate, duration_sec):
    import math
    notes = [261.63, 329.63, 392.00, 523.25, 392.00, 329.63, 293.66, 349.23, 440.00, 587.33, 440.00, 349.23]
    total = int(rate * duration_sec)
    step = max(1, total // len(notes))
    pcm = bytearray(total * 4)
    for i in range(total):
        ni = min(len(notes) - 1, i // step)
        pos_in = (i % step) / step
        env = min(1.0, pos_in * 14.0) * ((1.0 - pos_in) ** 0.75)
        f = notes[ni]
        t = i / rate
        l = math.sin(2 * math.pi * f * t) * 0.55 + math.sin(2 * math.pi * f * 0.5 * t) * 0.25
        r = math.sin(2 * math.pi * f * 1.003 * t) * 0.55 + math.sin(2 * math.pi * f * 2.0 * t) * 0.18
        sl = max(-32000, min(32000, int(l * env * 22000)))
        sr = max(-32000, min(32000, int(r * env * 22000)))
        struct.pack_into("<hh", pcm, i * 4, sl, sr)
    return bytes(pcm)


def make_wav(rate=22050, duration_sec=3.6):
    pcm = synth_melody_pcm(rate, duration_sec)
    fmt = struct.pack("<HHIIHH", 1, 2, rate, rate * 4, 4, 16)
    return (b"RIFF" + struct.pack("<I", 36 + len(pcm)) + b"WAVE" +
            b"fmt " + struct.pack("<I", 16) + fmt +
            b"data" + struct.pack("<I", len(pcm)) + pcm)


def make_mp4_mjpeg(w, h, fps, nframes, frame_fn):
    def box(tag, body):
        return struct.pack(">I4s", 8 + len(body), tag) + body

    jpg_frames = [make_jpeg(w, h, frame_fn(fi, w, h)) for fi in range(nframes)]
    arate = 22050
    dur_sec = nframes / fps
    apcm = synth_melody_pcm(arate, dur_sec)

    ftyp = box(b"ftyp", b"isom\x00\x00\x02\x00isomiso2mp41")
    mdat_start = len(ftyp) + 8
    v_offs = []
    mdat_body = bytearray()
    for jf in jpg_frames:
        v_offs.append(mdat_start + len(mdat_body))
        mdat_body += jf
    a_off = mdat_start + len(mdat_body)
    mdat_body += apcm
    mdat = box(b"mdat", bytes(mdat_body))

    # Video trak (MJPEG)
    tkhd_v = box(b"tkhd", struct.pack(">IIIIII8xHHHH36xII", 0x00000003, 0, 0, 1, 0, nframes * 1000 // fps, 0, 0, 0, 0, w << 16, h << 16))
    mdhd_v = box(b"mdhd", struct.pack(">IIIIIIH2x", 0, 0, 0, fps * 100, nframes * 100, 0, 0))
    hdlr_v = box(b"hdlr", b"\x00\x00\x00\x00mhlrvide" + b"\x00" * 12 + b"LumanovVideo\x00")
    v_entry = struct.pack(">6xH16xHHII4xH32sH2x", 1, w, h, 0x00480000, 0x00480000, 1, b"\x05MJPEG", 24)
    stsd_v = box(b"stsd", struct.pack(">II", 0, 1) + box(b"jpeg", v_entry))
    stts_v = box(b"stts", struct.pack(">IIII", 0, 1, nframes, 100))
    stsc_v = box(b"stsc", struct.pack(">IIIII", 0, 1, 1, 1, 1))
    stsz_v = box(b"stsz", struct.pack(">III", 0, 0, nframes) + b"".join(struct.pack(">I", len(f)) for f in jpg_frames))
    stco_v = box(b"stco", struct.pack(">II", 0, nframes) + b"".join(struct.pack(">I", o) for o in v_offs))
    stbl_v = box(b"stbl", stsd_v + stts_v + stsc_v + stsz_v + stco_v)
    minf_v = box(b"minf", box(b"vmhd", struct.pack(">II", 1, 0)) + stbl_v)
    trak_v = box(b"trak", tkhd_v + box(b"mdia", mdhd_v + hdlr_v + minf_v))

    # Audio trak (16-bit LE stereo PCM 'sowt')
    nsamp_a = len(apcm) // 4
    tkhd_a = box(b"tkhd", struct.pack(">IIIIII8xHHHH36xII", 0x00000003, 0, 0, 2, 0, nframes * 1000 // fps, 0, 0, 0x0100, 0, 0, 0))
    mdhd_a = box(b"mdhd", struct.pack(">IIIIIIH2x", 0, 0, 0, arate, nsamp_a, 0, 0))
    hdlr_a = box(b"hdlr", b"\x00\x00\x00\x00mhlrsoun" + b"\x00" * 12 + b"LumanovAudio\x00")
    a_entry = struct.pack(">6xH8xHH2x2xI", 1, 2, 16, arate << 16)
    stsd_a = box(b"stsd", struct.pack(">II", 0, 1) + box(b"sowt", a_entry))
    stts_a = box(b"stts", struct.pack(">IIII", 0, 1, nsamp_a, 1))
    stsc_a = box(b"stsc", struct.pack(">IIIII", 0, 1, 1, nsamp_a, 1))
    stsz_a = box(b"stsz", struct.pack(">III", 0, 4, nsamp_a))
    stco_a = box(b"stco", struct.pack(">III", 0, 1, a_off))
    stbl_a = box(b"stbl", stsd_a + stts_a + stsc_a + stsz_a + stco_a)
    minf_a = box(b"minf", box(b"smhd", struct.pack(">II", 0, 0)) + stbl_a)
    trak_a = box(b"trak", tkhd_a + box(b"mdia", mdhd_a + hdlr_a + minf_a))

    mvhd = box(b"mvhd", struct.pack(">IIIIIIIH10x36x6I", 0, 0, 0, 1000, nframes * 1000 // fps, 0x00010000, 0x01000000, 0, 0, 0, 0, 0, 0, 3))
    moov = box(b"moov", mvhd + trak_v + trak_a)
    return ftyp + mdat + moov


def main():
    if len(sys.argv) != 5:
        sys.exit(__doc__)
    out, size_mb, bindir, rootfs = sys.argv[1], int(sys.argv[2]), sys.argv[3], sys.argv[4]
    fs = LumFS(size_mb, "LumanovHD")
    fs.lookup_dir("/bin")
    for name in sorted(os.listdir(bindir)):
        with open(os.path.join(bindir, name), "rb") as f:
            ino = fs.add_file("/bin/" + name, f.read())
            fs.inodes[ino]["mode"] = 0o755
    for dirpath, dirnames, filenames in os.walk(rootfs):
        dirnames.sort()
        rel = "/" + os.path.relpath(dirpath, rootfs).replace(os.sep, "/").lstrip("./")
        fs.lookup_dir(rel)
        for name in sorted(filenames):
            if name == ".DS_Store":
                continue
            with open(os.path.join(dirpath, name), "rb") as f:
                data = f.read()
            # metin dosyalarinda @SURUM@ -> Makefile'daki VERSION
            data = data.replace(b"@SURUM@", os.environ.get("LUM_VERSION", "?").encode())
            fs.add_file(rel.rstrip("/") + "/" + name, data)
    # kurulum uygulamasi icin onyukleme alani (MBR + stage2 + kernel, LBA 0..4095)
    boot = os.environ.get("LUM_BOOTAREA")
    if boot:
        with open(boot, "rb") as f:
            fs.add_file("/sistem/onyukleme.bin", f.read())
        fs.chown("/sistem/onyukleme.bin", 0, 0o644)
    # CoW gosterimi icin 2 MB'lik ornek dosya + coklu ortam ornekleri (JPEG, ICO, PNG, QOI, BMP, MP4, WAV, LMV1)
    pattern = b"".join(("LumanovOS blok %06d\n" % i).encode().ljust(64, b".") for i in range(32768))
    fs.add_file("/home/lumanov/buyuk.dat", pattern)
    cap_w, cap_h = 288, 176
    cap_px = [cappadocia_px(x, y, cap_w, cap_h) for y in range(cap_h) for x in range(cap_w)]
    fs.add_file("/home/lumanov/Resimler/kapadokya.jpg", make_jpeg(cap_w, cap_h, cap_px))
    fs.add_file("/home/lumanov/Resimler/lumanov_simge.ico", make_ico())
    fs.add_file("/home/lumanov/Resimler/kuzey_isiklari.png", make_png(320, 180, aurora_px))
    fs.add_file("/home/lumanov/Resimler/gunbatimi.bmp", make_bmp(320, 200, sunset_px))
    fs.add_file("/home/lumanov/Resimler/geometri.qoi", make_qoi(280, 200, geo_px))
    fs.add_file("/home/lumanov/Videolar/galaksi_tanitim.mp4", make_mp4_mjpeg(256, 144, 15, 30, solar_video_frame))
    fs.add_file("/home/lumanov/Videolar/uzay_melodisi.wav", make_wav(22050, 3.6))
    fs.add_file("/home/lumanov/Videolar/gunes_sistemi.lmv", make_lmv1(288, 168, 24, 72, 16, solar_video_frame))
    fs.add_file("/home/lumanov/Videolar/ekolayzer.lmv", make_lmv1(288, 168, 24, 60, 15, eq_video_frame))
    fs.lookup_dir("/home/lumanov/.cop")
    # git bos klasorleri saklamaz: sistemin bekledigi dizinler burada olusur
    for d in ("/tmp", "/root", "/home/lumanov/Belgeler", "/home/lumanov/Resimler", "/home/lumanov/Videolar"):
        fs.lookup_dir(d)
    # izinler: kullanici ev dizini kendisinin (1000), parola dosyasi sadece root
    fs.chown("/home/lumanov", 1000, 0o700, recursive=True)
    fs.chown("/etc/parolalar", 0, 0o600)
    fs.chown("/tmp", 0, 0o777)
    fs.finish(out)


if __name__ == "__main__":
    main()
