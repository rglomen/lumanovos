#!/usr/bin/env python3
"""LumanovOS Yuksek Cozunurluklu Yazi Tipi ve Vektor Simge Paketi Ureticisi (tools/mkfont.py).

macOS CoreText + CoreGraphics uzerinden San Francisco / Helvetica Neue / Arial ve SF Mono
yazi tiplerini 8-bit (256 seviye) kenar yumusatmali (anti-aliased) glif atlaslarina ve
4x supersampled (256x256 -> 64x64) RGBA32 masaustu simgelerine donusturur.

Cikti: rootfs/etc/sistem.luf ("LUMF" v1 ikili paketi)
"""
import ctypes
import ctypes.util
import math
import os
import struct
import sys
import zlib

cg = ctypes.CDLL("/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics")
ct = ctypes.CDLL("/System/Library/Frameworks/CoreText.framework/CoreText")
cf = ctypes.CDLL("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation")


class CGPoint(ctypes.Structure):
    _fields_ = [("x", ctypes.c_double), ("y", ctypes.c_double)]


class CGSize(ctypes.Structure):
    _fields_ = [("width", ctypes.c_double), ("height", ctypes.c_double)]


class CGRect(ctypes.Structure):
    _fields_ = [("origin", CGPoint), ("size", CGSize)]


kCFStringEncodingUTF8 = 0x08000100
kCGImageAlphaNone = 0

cf.CFStringCreateWithCString.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_uint32]
cf.CFStringCreateWithCString.restype = ctypes.c_void_p
cf.CFURLCreateWithFileSystemPath.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_long, ctypes.c_bool]
cf.CFURLCreateWithFileSystemPath.restype = ctypes.c_void_p
cf.CFRelease.argtypes = [ctypes.c_void_p]

ct.CTFontManagerCreateFontDescriptorsFromURL.argtypes = [ctypes.c_void_p]
ct.CTFontManagerCreateFontDescriptorsFromURL.restype = ctypes.c_void_p
cf.CFArrayGetCount.argtypes = [ctypes.c_void_p]
cf.CFArrayGetCount.restype = ctypes.c_long
cf.CFArrayGetValueAtIndex.argtypes = [ctypes.c_void_p, ctypes.c_long]
cf.CFArrayGetValueAtIndex.restype = ctypes.c_void_p

ct.CTFontCreateWithFontDescriptor.argtypes = [ctypes.c_void_p, ctypes.c_double, ctypes.c_void_p]
ct.CTFontCreateWithFontDescriptor.restype = ctypes.c_void_p
ct.CTFontCreateWithName.argtypes = [ctypes.c_void_p, ctypes.c_double, ctypes.c_void_p]
ct.CTFontCreateWithName.restype = ctypes.c_void_p
ct.CTFontCreateCopyWithSymbolicTraits.argtypes = [ctypes.c_void_p, ctypes.c_double, ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32]
ct.CTFontCreateCopyWithSymbolicTraits.restype = ctypes.c_void_p

ct.CTFontGetAscent.argtypes = [ctypes.c_void_p]
ct.CTFontGetAscent.restype = ctypes.c_double
ct.CTFontGetDescent.argtypes = [ctypes.c_void_p]
ct.CTFontGetDescent.restype = ctypes.c_double
ct.CTFontGetGlyphsForCharacters.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint16), ctypes.POINTER(ctypes.c_uint16), ctypes.c_long]
ct.CTFontGetGlyphsForCharacters.restype = ctypes.c_bool
ct.CTFontGetAdvancesForGlyphs.argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint16), ctypes.POINTER(CGSize), ctypes.c_long]
ct.CTFontGetAdvancesForGlyphs.restype = ctypes.c_double
ct.CTFontDrawGlyphs.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint16), ctypes.POINTER(CGPoint), ctypes.c_size_t, ctypes.c_void_p]

cg.CGColorSpaceCreateDeviceGray.restype = ctypes.c_void_p
cg.CGBitmapContextCreate.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_size_t, ctypes.c_size_t, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_uint32]
cg.CGBitmapContextCreate.restype = ctypes.c_void_p
cg.CGContextSetGrayFillColor.argtypes = [ctypes.c_void_p, ctypes.c_double, ctypes.c_double]
cg.CGContextFillRect.argtypes = [ctypes.c_void_p, CGRect]
cg.CGContextSetAllowsAntialiasing.argtypes = [ctypes.c_void_p, ctypes.c_bool]
cg.CGContextSetShouldAntialias.argtypes = [ctypes.c_void_p, ctypes.c_bool]
cg.CGContextSetAllowsFontSmoothing.argtypes = [ctypes.c_void_p, ctypes.c_bool]
cg.CGContextSetShouldSmoothFonts.argtypes = [ctypes.c_void_p, ctypes.c_bool]
cg.CGContextRelease.argtypes = [ctypes.c_void_p]


def cfstr(s):
    return cf.CFStringCreateWithCString(None, s.encode("utf-8"), kCFStringEncodingUTF8)


def load_named_font(postscript_name, size):
    name = cfstr(postscript_name)
    f = ct.CTFontCreateWithName(name, float(size), None)
    cf.CFRelease(name)
    return f


def build_charset(full=True):
    cps = list(range(32, 127))
    extra = (
        "ğĞıİşŞçÇöÖüÜâÂîÎûÛéÉäÄàÀáÁíÍóÓúÚñÑß"
        "•…–—−×÷±°·©®™€₺‘’“”«»‹›←→↑↓↻✓▶◀█"
    )
    if not full:
        extra = "ğĞıİşŞçÇöÖüÜâÂ•…–—−×÷±°←→"
    for ch in extra:
        cp = ord(ch)
        if cp not in cps:
            cps.append(cp)
    cps.sort()
    return cps


def rasterize_strike(font_primary, font_fallback, px_size, line_h, y_Adjust, cps, fixed_adv=0, synth_bold=False):
    gray_cs = cg.CGColorSpaceCreateDeviceGray()
    cw = max(64, px_size * 2 + 16)
    ch = max(64, line_h * 2 + 16)
    buf = (ctypes.c_uint8 * (cw * ch))()
    ctx = cg.CGBitmapContextCreate(buf, cw, ch, 8, cw, gray_cs, kCGImageAlphaNone)
    cg.CGContextSetAllowsAntialiasing(ctx, True)
    cg.CGContextSetShouldAntialias(ctx, True)
    cg.CGContextSetAllowsFontSmoothing(ctx, False)
    cg.CGContextSetShouldSmoothFonts(ctx, False)

    asc = ct.CTFontGetAscent(font_primary)
    dsc = ct.CTFontGetDescent(font_primary)
    # Satir ortalamasi icin temel cizgi (baseline): ustten itibaren piksel cinsinden
    top_base = int(round((line_h + asc - dsc) * 0.5)) + y_Adjust

    glyph_entries = []
    bitmaps = bytearray()

    pad_x = 12
    base_y_cg = 20  # CoreGraphics'te y asagidan yukariya artar

    for cp in cps:
        uch = (ctypes.c_uint16 * 1)(cp)
        gl = (ctypes.c_uint16 * 1)(0)
        f_use = font_primary
        if not ct.CTFontGetGlyphsForCharacters(f_use, uch, gl, 1) or gl[0] == 0:
            f_use = font_fallback
            if not ct.CTFontGetGlyphsForCharacters(f_use, uch, gl, 1) or gl[0] == 0:
                uch[0] = ord("?")
                f_use = font_primary
                ct.CTFontGetGlyphsForCharacters(f_use, uch, gl, 1)

        adv_sz = CGSize()
        ct.CTFontGetAdvancesForGlyphs(f_use, 0, gl, ctypes.byref(adv_sz), 1)
        adv = fixed_adv if fixed_adv > 0 else max(1, int(round(adv_sz.width)))

        ctypes.memset(buf, 0, cw * ch)
        cg.CGContextSetGrayFillColor(ctx, 1.0, 1.0)
        draw_x = float(pad_x)
        if fixed_adv > 0 and adv_sz.width > 0:
            draw_x += (fixed_adv - adv_sz.width) * 0.5
        pt = (CGPoint * 1)(CGPoint(draw_x, float(base_y_cg)))
        ct.CTFontDrawGlyphs(f_use, gl, pt, 1, ctx)
        if synth_bold:
            pt2 = (CGPoint * 1)(CGPoint(draw_x + 0.65, float(base_y_cg)))
            ct.CTFontDrawGlyphs(f_use, gl, pt2, 1, ctx)

        # Dolu piksellerin sinir kutusunu bul (CGBitmapContext'te satir 0 en ust satirdir!
        # CG koordinatinda y=base_y_cg, ustten ch - 1 - base_y_cg satirina denk gelir)
        baseline_row = ch - 1 - base_y_cg
        x0, y0, x1, y1 = cw, ch, -1, -1
        raw = bytes(buf)
        for r in range(ch):
            row_slice = raw[r * cw:(r + 1) * cw]
            if any(row_slice):
                if r < y0:
                    y0 = r
                if r > y1:
                    y1 = r
                for c in range(cw):
                    if row_slice[c]:
                        if c < x0:
                            x0 = c
                        if c > x1:
                            x1 = c

        if x1 < x0 or y1 < y0:
            glyph_entries.append((cp, 0, 0, 0, 0, adv, 0))
            continue

        gw = x1 - x0 + 1
        gh = y1 - y0 + 1
        xoff = x0 - pad_x
        yoff = top_base + (y0 - baseline_row)
        data_off = len(bitmaps)
        for r in range(y0, y1 + 1):
            for v in raw[r * cw + x0:r * cw + x1 + 1]:
                # LCD kontrast egri duzeltmesi: ince hatlar net, kenar gecisleri kadife yumusak
                gv = min(255, int((v / 255.0) ** 0.72 * 265.0 + 0.5))
                bitmaps.append(gv)
        glyph_entries.append((cp, xoff, yoff, gw, gh, adv, data_off))

    cg.CGContextRelease(ctx)
    cf.CFRelease(gray_cs)
    return top_base, glyph_entries, bytes(bitmaps)


# ---------------- 4x Supersampled Yuksek Cozunurluklu Simgeler (64x64 RGBA) ----------------
def clamp8(v):
    return 0 if v < 0 else (255 if v > 255 else int(v + 0.5))


def lerp(a, b, t):
    return a + (b - a) * t


def mix_rgb(c1, c2, t):
    return (lerp(c1[0], c2[0], t), lerp(c1[1], c2[1], t), lerp(c1[2], c2[2], t))


def sd_round_box(px, py, cx, cy, hw, hh, r):
    qx = abs(px - cx) - (hw - r)
    qy = abs(py - cy) - (hh - r)
    out_d = math.hypot(max(qx, 0.0), max(qy, 0.0))
    in_d = min(max(qx, qy), 0.0)
    return out_d + in_d - r


def sd_segment(px, py, ax, ay, bx, by):
    pax, pay = px - ax, py - ay
    bax, bay = bx - ax, by - ay
    denom = bax * bax + bay * bay
    h = 0.0 if denom == 0 else max(0.0, min(1.0, (pax * bax + pay * bay) / denom))
    return math.hypot(pax - bax * h, pay - bay * h)


def load_png_rgba8(path):
    if not os.path.exists(path):
        return None
    with open(path, "rb") as fp:
        data = fp.read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        return None
    pos = 8
    w = h = 0
    idat = bytearray()
    while pos + 8 <= len(data):
        clen, ctype = struct.unpack(">I4s", data[pos:pos + 8])
        chunk = data[pos + 8:pos + 8 + clen]
        pos += 12 + clen
        if ctype == b"IHDR":
            w, h, bd, ct = struct.unpack(">IIBB", chunk[:10])
            if bd != 8 or ct != 6:
                return None
        elif ctype == b"IDAT":
            idat += chunk
        elif ctype == b"IEND":
            break
    raw = zlib.decompress(bytes(idat))
    stride = w * 4
    px = bytearray(w * h * 4)
    for y in range(h):
        rs = y * (stride + 1)
        flt = raw[rs]
        row = bytearray(raw[rs + 1:rs + 1 + stride])
        prev = px[(y - 1) * stride:y * stride] if y > 0 else bytes(stride)
        if flt == 1:
            for i in range(4, stride):
                row[i] = (row[i] + row[i - 4]) & 0xFF
        elif flt == 2:
            for i in range(stride):
                row[i] = (row[i] + prev[i]) & 0xFF
        elif flt == 3:
            for i in range(stride):
                a = row[i - 4] if i >= 4 else 0
                row[i] = (row[i] + ((a + prev[i]) >> 1)) & 0xFF
        elif flt == 4:
            for i in range(stride):
                a = row[i - 4] if i >= 4 else 0
                b = prev[i]
                c = prev[i - 4] if i >= 4 else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                row[i] = (row[i] + pr) & 0xFF
        px[y * stride:(y + 1) * stride] = row
    return (w, h, bytes(px))


_FF_PNG = load_png_rgba8("rootfs/usr/lib/firefox-esr/browser/chrome/icons/default/default128.png")


def render_icon_64(kind):
    """64x64 piksel, her piksel 4x4 (toplam 16 alt-ornek) SDF ile kenar yumusatmali uretilir."""
    W = 64
    out = bytearray(W * W * 4)

    def sample_pixel(px, py):
        # px, py in [0..64]
        # 0..11: uygulama squircle tabanli veya ozel sekilli
        # Yumusak alt golge
        sh_d = sd_round_box(px, py - 1.6, 32.0, 32.0, 27.5, 27.5, 13.0)
        sh_a = max(0.0, min(1.0, (2.8 - sh_d) / 4.2)) * 0.28

        if kind == 12:  # ICON_FOLDER (bagimsiz macOS mavi klasor)
            tab_d = sd_round_box(px, py, 20.0, 18.0, 13.0, 7.0, 4.0)
            back_d = sd_round_box(px, py, 32.0, 31.0, 27.0, 18.0, 5.0)
            front_d = sd_round_box(px, py, 32.0, 36.0, 27.5, 16.5, 5.5)
            d_all = min(tab_d, back_d, front_d)
            if d_all > 0.7:
                return (0, 0, 0, sh_a * 0.5)
            cov = max(0.0, min(1.0, 0.5 - d_all))
            if front_d <= 0.3:
                t = max(0.0, min(1.0, (py - 19.5) / 33.0))
                col = mix_rgb((118, 204, 255), (36, 138, 238), t)
                if abs(py - 20.5) < 1.0:
                    col = mix_rgb(col, (195, 235, 255), 0.55)
            else:
                col = (72, 158, 232)
            return (col[0], col[1], col[2], cov)

        if kind == 13:  # ICON_FILE (kivrimli beyaz belge)
            doc_d = sd_round_box(px, py, 32.0, 32.0, 20.0, 26.0, 4.0)
            fold_cut = (px - 38.0) + (18.0 - py)
            d = max(doc_d, -fold_cut if (px > 38.0 and py < 18.0) else -999.0)
            if doc_d > 0.7:
                return (0, 0, 0, sh_a * 0.5)
            if px > 38.0 and py < 18.0 and (px - 38.0) > (py - 6.0):
                return (0, 0, 0, 0.0)
            cov = max(0.0, min(1.0, 0.5 - doc_d))
            t = (py - 6.0) / 52.0
            col = mix_rgb((255, 255, 255), (232, 236, 244), t)
            if px >= 38.0 and py <= 18.0:
                col = (206, 214, 228)
            elif doc_d > -1.2:
                col = (182, 190, 204)
            else:
                for ly in (26.0, 33.0, 40.0, 47.0):
                    ld = sd_round_box(px, py, 31.0, ly, 12.5, 1.3, 1.0)
                    if ld < 0.3:
                        col = mix_rgb(col, (170, 182, 202), max(0.0, min(1.0, 0.5 - ld)))
            return (col[0], col[1], col[2], cov)

        if kind == 7:  # ICON_TRASH (metalik cop sepeti)
            can_d = sd_round_box(px, py, 32.0, 35.5, 18.5 + (35.5 - py) * 0.08, 21.0, 5.0)
            lid_d = sd_round_box(px, py, 32.0, 12.5, 21.5, 3.0, 2.2)
            hdl_d = sd_round_box(px, py, 32.0, 8.8, 6.5, 2.0, 1.5)
            d = min(can_d, lid_d, hdl_d)
            if d > 0.7:
                return (0, 0, 0, sh_a * 0.6)
            cov = max(0.0, min(1.0, 0.5 - d))
            tx = (px - 13.0) / 38.0
            col = mix_rgb((242, 245, 250), (176, 182, 194), abs(tx - 0.38) * 1.4)
            if lid_d < 0.3 or hdl_d < 0.3:
                col = mix_rgb((215, 220, 228), (150, 156, 168), (py - 7.0) / 9.0)
            else:
                for sx in (23.0, 32.0, 41.0):
                    sd = sd_round_box(px, py, sx, 36.5, 1.5, 13.5, 1.2)
                    if sd < 0.4:
                        col = mix_rgb(col, (132, 138, 150), max(0.0, min(1.0, 0.5 - sd)))
            return (col[0], col[1], col[2], cov)

        if kind == 8:  # ICON_DISK (aluminyum NVMe/SSD surucu)
            drv_d = sd_round_box(px, py, 32.0, 34.0, 26.0, 18.0, 6.0)
            if drv_d > 0.7:
                return (0, 0, 0, sh_a * 0.6)
            cov = max(0.0, min(1.0, 0.5 - drv_d))
            t = max(0.0, min(1.0, (py - 16.0) / 36.0))
            col = mix_rgb((242, 244, 248), (168, 174, 186), t)
            front_d = sd_round_box(px, py, 32.0, 44.5, 24.0, 5.0, 3.0)
            if front_d < 0.3:
                col = (96, 102, 114)
                led = math.hypot(px - 47.0, py - 44.5) - 2.4
                if led < 0.5:
                    col = mix_rgb(col, (60, 235, 110), max(0.0, min(1.0, 0.5 - led)))
            return (col[0], col[1], col[2], cov)

        # Standart macOS Squircle ikonu
        sq_d = sd_round_box(px, py, 32.0, 32.0, 27.5, 27.5, 13.2)
        if sq_d > 0.7:
            return (0, 0, 0, sh_a)
        cov = max(0.0, min(1.0, 0.5 - sq_d))
        ty = max(0.0, min(1.0, (py - 4.5) / 55.0))

        # Arka plan gradyani
        bgs = {
            0: ((58, 62, 70), (20, 22, 27)),       # TERMINAL
            1: ((98, 202, 255), (20, 112, 236)),   # FILES
            2: ((255, 252, 244), (238, 234, 224)), # NOTES
            3: ((48, 54, 64), (18, 22, 28)),       # MONITOR
            4: ((82, 84, 92), (38, 40, 46)),       # CALC
            5: ((68, 162, 255), (14, 92, 222)),    # ABOUT
            6: ((168, 174, 184), (96, 102, 112)),  # SETTINGS
            9: ((255, 134, 92), (134, 62, 218)),   # PHOTOS
            10: ((255, 86, 108), (168, 24, 74)),   # VIDEO
            11: ((56, 204, 255), (8, 98, 228)),    # BROWSER
            14: ((44, 34, 88), (18, 14, 42)),      # FIREFOX
        }
        top_c, bot_c = bgs.get(kind, ((100, 100, 100), (50, 50, 50)))
        col = mix_rgb(top_c, bot_c, ty)

        # Ust ic isik halkasi (ince cam parlakligi)
        if -1.3 < sq_d < 0.0 and py < 28.0:
            col = mix_rgb(col, (255, 255, 255), 0.25)

        if kind == 0:  # TERMINAL: ic ekran + ">_"
            in_d = sd_round_box(px, py, 32.0, 32.0, 23.5, 23.5, 10.0)
            if in_d < 0.0:
                col = mix_rgb((24, 26, 32), (14, 16, 20), ty)
            d1 = sd_segment(px, py, 16.5, 21.0, 26.5, 28.5) - 2.3
            d2 = sd_segment(px, py, 26.5, 28.5, 16.5, 36.0) - 2.3
            d3 = sd_segment(px, py, 31.0, 38.0, 44.0, 38.0) - 2.2
            sym = min(d1, d2, d3)
            if sym < 0.6:
                col = mix_rgb(col, (72, 242, 128), max(0.0, min(1.0, 0.5 - sym)))

        elif kind == 1:  # FILES: gulen Finder / beyaz-mavi klasor
            fd = sd_round_box(px, py, 32.0, 35.0, 18.5, 13.0, 4.0)
            td = sd_round_box(px, py, 23.0, 22.0, 9.0, 4.5, 2.8)
            d = min(fd, td)
            if d < 0.6:
                fcol = (245, 250, 255) if fd <= td else (195, 230, 255)
                col = mix_rgb(col, fcol, max(0.0, min(1.0, 0.5 - d)))

        elif kind == 2:  # NOTES: sari baslik + defter cizgileri
            if py < 19.5:
                col = mix_rgb((255, 214, 30), (244, 184, 0), py / 19.5)
            elif py < 21.0:
                col = (218, 175, 40)
            else:
                for ly in (28.0, 36.0, 44.0, 51.0):
                    ld = sd_round_box(px, py, 32.0, ly, 18.0, 1.0, 0.8)
                    if ld < 0.5:
                        col = mix_rgb(col, (196, 194, 186), max(0.0, min(1.0, 0.5 - ld)))

        elif kind == 3:  # MONITOR: EKG nabiz dalgasi + cubuklar
            pts = [(12, 38), (21, 38), (26, 22), (32, 46), (38, 16), (43, 38), (52, 38)]
            md = 99.0
            for i in range(len(pts) - 1):
                md = min(md, sd_segment(px, py, pts[i][0], pts[i][1], pts[i + 1][0], pts[i + 1][1]) - 2.1)
            if md < 1.8:
                col = mix_rgb(col, (52, 235, 120), max(0.0, min(1.0, (1.8 - md) * 0.45)))
            if md < 0.6:
                col = mix_rgb(col, (110, 255, 165), max(0.0, min(1.0, 0.5 - md)))

        elif kind == 4:  # CALC: 2x2 yuvarlak tuslar (sag alt turuncu '=')
            centers = [(22, 22, (215, 218, 224)), (42, 22, (215, 218, 224)),
                       (22, 42, (215, 218, 224)), (42, 42, (255, 159, 10))]
            for cx0, cy0, bcol in centers:
                bd = math.hypot(px - cx0, py - cy0) - 7.4
                if bd < 0.6:
                    col = mix_rgb(col, bcol, max(0.0, min(1.0, 0.5 - bd)))

        elif kind == 5:  # ABOUT: parlak beyaz halka + 'L'
            ring = abs(math.hypot(px - 32.0, py - 32.0) - 18.5) - 2.2
            l1 = sd_segment(px, py, 27.0, 22.0, 27.0, 41.0) - 2.7
            l2 = sd_segment(px, py, 27.0, 41.0, 39.5, 41.0) - 2.7
            d = min(ring, l1, l2)
            if d < 0.6:
                col = mix_rgb(col, (255, 255, 255), max(0.0, min(1.0, 0.5 - d)))

        elif kind == 6:  # SETTINGS: disli cark
            dx, dy = px - 32.0, py - 32.0
            r = math.hypot(dx, dy)
            ang = math.atan2(dy, dx)
            tooth = math.cos(ang * 8.0) * 3.0
            gd = max(r - (17.5 + max(0.0, tooth)), 7.2 - r)
            if gd < 0.6:
                col = mix_rgb(col, (244, 246, 250), max(0.0, min(1.0, 0.5 - gd)))

        elif kind == 9:  # PHOTOS: gunes + yumusak dag silueti
            sun = math.hypot(px - 42.0, py - 21.0) - 6.8
            if sun < 0.6:
                col = mix_rgb(col, (255, 236, 140), max(0.0, min(1.0, 0.5 - sun)))
            m1 = py - (52.0 - max(0.0, 18.0 - abs(px - 24.0) * 0.95))
            m2 = py - (54.0 - max(0.0, 14.0 - abs(px - 42.0) * 0.95))
            md = min(m1, m2)
            if md > -0.6 and py < 58.0:
                col = mix_rgb(col, (44, 34, 88), max(0.0, min(1.0, md + 0.5)))

        elif kind == 10:  # VIDEO: yuvarlatilmis beyaz Oynat ucgeni
            # Ucgen: (25, 19) -> (25, 45) -> (46, 32)
            e1 = (25.0 - px)
            e2 = ((px - 25.0) * 13.0 + (py - 19.0) * 21.0) / math.hypot(13, 21) - 16.5
            # Signed triangle SDF yaklasimi:
            s1 = sd_segment(px, py, 25.5, 20.5, 25.5, 43.5)
            s2 = sd_segment(px, py, 25.5, 20.5, 44.5, 32.0)
            s3 = sd_segment(px, py, 25.5, 43.5, 44.5, 32.0)
            inside = (px >= 25.5) and (abs(py - 32.0) <= 11.5 * (44.5 - px) / 19.0)
            td = (-min(s1, s2, s3) if inside else min(s1, s2, s3)) - 2.0
            if td < 0.6:
                col = mix_rgb(col, (255, 255, 255), max(0.0, min(1.0, 0.5 - td)))

        elif kind == 11:  # BROWSER: pusula / kure halkasi + kirmizi-beyaz ibre
            dx, dy = px - 32.0, py - 32.0
            r = math.hypot(dx, dy)
            ring = abs(r - 19.5) - 1.8
            if ring < 0.6:
                col = mix_rgb(col, (255, 255, 255), max(0.0, min(1.0, 0.5 - ring)))
            # Pusula ibresi (45 derece egik elmas)
            u = (dx + dy) * 0.7071
            v = (dy - dx) * 0.7071
            nd = abs(v) - max(0.0, 4.2 * (1.0 - abs(u) / 15.5))
            if abs(u) <= 15.8 and nd < 0.6:
                ncol = (255, 82, 74) if u > 0 else (255, 255, 255)
                col = mix_rgb(col, ncol, max(0.0, min(1.0, 0.5 - nd)))

        elif kind == 14:  # FIREFOX: 128x128 resmi logo cift-dogrusal ornekleme veya ates tilkisi kuresi
            if _FF_PNG is not None:
                fw, fh, fpx = _FF_PNG
                fx = (px - 7.5) / 49.0 * (fw - 1)
                fy = (py - 7.5) / 49.0 * (fh - 1)
                if 0.0 <= fx <= fw - 1 and 0.0 <= fy <= fh - 1:
                    x0, y0 = int(fx), int(fy)
                    x1, y1 = min(fw - 1, x0 + 1), min(fh - 1, y0 + 1)
                    tx, ty2 = fx - x0, fy - y0
                    def _p(ix, iy):
                        o = (iy * fw + ix) * 4
                        return fpx[o], fpx[o + 1], fpx[o + 2], fpx[o + 3] / 255.0
                    p00, p10, p01, p11 = _p(x0, y0), _p(x1, y0), _p(x0, y1), _p(x1, y1)
                    fa = lerp(lerp(p00[3], p10[3], tx), lerp(p01[3], p11[3], tx), ty2)
                    if fa > 0.004:
                        fr = lerp(lerp(p00[0] * p00[3], p10[0] * p10[3], tx), lerp(p01[0] * p01[3], p11[0] * p11[3], tx), ty2) / fa
                        fg = lerp(lerp(p00[1] * p00[3], p10[1] * p10[3], tx), lerp(p01[1] * p01[3], p11[1] * p11[3], tx), ty2) / fa
                        fb = lerp(lerp(p00[2] * p00[3], p10[2] * p10[3], tx), lerp(p01[2] * p01[3], p11[2] * p11[3], tx), ty2) / fa
                        col = mix_rgb(col, (fr, fg, fb), fa)
            else:
                gd = math.hypot(px - 32.0, py - 33.0) - 17.5
                if gd < 0.6:
                    col = mix_rgb(col, (126, 62, 242), max(0.0, min(1.0, 0.5 - gd)))
                fd = abs(math.hypot(px - 32.0, py - 32.0) - 14.5) - 5.2
                if fd < 0.6:
                    fc = mix_rgb((255, 206, 54), (255, 72, 36), max(0.0, min(1.0, (py - 14.0) / 34.0)))
                    col = mix_rgb(col, fc, max(0.0, min(1.0, 0.5 - fd)))

        return (col[0], col[1], col[2], cov)

    # 3x3 alt-piksel ornekleme (9x supersampling!)
    offsets = (0.17, 0.5, 0.83)
    for y in range(W):
        for x in range(W):
            sr = sg = sb = sa = 0.0
            for oy in offsets:
                for ox in offsets:
                    r, g, b, a = sample_pixel(x + ox, y + oy)
                    sr += r * a
                    sg += g * a
                    sb += b * a
                    sa += a
            sa /= 9.0
            if sa > 0.002:
                inv = 1.0 / (sa * 9.0)
                r8, g8, b8, a8 = clamp8(sr * inv), clamp8(sg * inv), clamp8(sb * inv), clamp8(sa * 255.0)
            else:
                r8 = g8 = b8 = a8 = 0
            off = (y * W + x) * 4
            out[off:off + 4] = struct.pack("<BBBB", b8, g8, r8, a8)  # 0xAARRGGBB little-endian!
    return bytes(out)


def main():
    out_path = sys.argv[1] if len(sys.argv) > 1 else "rootfs/etc/sistem.luf"
    os.makedirs(os.path.dirname(out_path), exist_ok=True)

    cps_full = build_charset(full=True)
    cps_hero = build_charset(full=False)

    # 6 Strike tanimi: (font_adi, yedek_ad, boyut_px, satir_yuksekligi, y_duzeltme, mono_genislik, kume)
    strike_specs = [
        ("HelveticaNeue-Medium", "ArialMT",       13.5, 16, 0, 0, cps_full),  # 0: Normal UI
        ("HelveticaNeue-Bold",   "Arial-BoldMT",  13.5, 16, 0, 0, cps_full),  # 1: Kalin UI
        ("HelveticaNeue-Bold",   "Arial-BoldMT",  22.0, 32, 0, 0, cps_full),  # 2: Baslik (scale=2)
        ("HelveticaNeue-Bold",   "Arial-BoldMT",  34.0, 48, 0, 0, cps_hero),  # 3: Buyuk (scale=3/4)
        ("HelveticaNeue-Light",  "HelveticaNeue", 74.0, 112, 0, 0, cps_hero), # 4: Giris Saati (scale>=5)
        ("Menlo-Regular",        "CourierNewPSMT",12.5, 16, 0, 8, cps_full),  # 5: Terminal Monospace (8x16)
        # Tarayici (web) yazi tipleri
        ("HelveticaNeue",        "ArialMT",       15.0, 20, 0, 0, cps_full),  # 6: web govde
        ("HelveticaNeue-Bold",   "Arial-BoldMT",  15.0, 20, 0, 0, cps_full),  # 7: web kalin
        ("HelveticaNeue-Italic", "Arial-ItalicMT",15.0, 20, 0, 0, cps_full),  # 8: web italik
        ("HelveticaNeue-Bold",   "Arial-BoldMT",  18.0, 24, 0, 0, cps_full),  # 9: h3
        ("HelveticaNeue-Bold",   "Arial-BoldMT",  28.0, 36, 0, 0, cps_full),  # 10: h1
        ("Menlo-Regular",        "CourierNewPSMT",13.0, 18, 0, 0, cps_full),  # 11: web kod
        ("HelveticaNeue",        "ArialMT",       12.0, 16, 0, 0, cps_full),  # 12: kucuk
        ("HelveticaNeue",        "ArialMT",       18.0, 24, 0, 0, cps_full),  # 13: buyuk govde
    ]

    strikes_data = []
    for fname, fbname, px_sz, lh, yadj, fadv, cps in strike_specs:
        fp = load_named_font(fname, px_sz)
        fb = load_named_font(fbname, px_sz)
        asc, entries, bmp = rasterize_strike(fp, fb, int(round(px_sz)), lh, yadj, cps, fixed_adv=fadv, synth_bold=False)
        cf.CFRelease(fp)
        cf.CFRelease(fb)
        strikes_data.append((int(round(px_sz)), lh, asc, entries, bmp))

    icons_bin = bytearray()
    for k in range(15):
        icons_bin += render_icon_64(k)

    # Ikili paketleme ("LUMF", ver=1, nstrikes=6, nicons=14, icon_dim=64)
    nstrikes = len(strikes_data)
    hdr_size = 20
    strikes_hdr_off = hdr_size
    cur_off = strikes_hdr_off + nstrikes * 16

    strike_hdrs = bytearray()
    payload = bytearray()

    for px_sz, lh, asc, entries, bmp in strikes_data:
        g_off = cur_off + len(payload)
        for cp, xoff, yoff, gw, gh, adv, doff in entries:
            payload += struct.pack("<IbbBBhHI", cp, xoff, yoff, gw, gh, adv, 0, doff)
        b_off = cur_off + len(payload)
        payload += bmp
        while len(payload) % 4 != 0:
            payload.append(0)
        strike_hdrs += struct.pack("<HHHHII", px_sz, lh, asc, len(entries), g_off, b_off)

    icons_off = cur_off + len(payload)
    payload += icons_bin

    top_hdr = struct.pack("<4sHHHHII", b"LUMF", 1, nstrikes, 15, 64, strikes_hdr_off, icons_off)
    blob = top_hdr + strike_hdrs + payload
    with open(out_path, "wb") as f:
        f.write(blob)
    print(f"  FONT {out_path}: {len(blob) // 1024} KB ({nstrikes} boyut, 15 yuksek cozunurluklu simge)")


if __name__ == "__main__":
    main()
