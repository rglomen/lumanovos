#!/usr/bin/env python3
"""LumanovOS dil araci (docs/DIL.md)

  python3 tools/dil.py cikar               kaynaklardan _("...") / N_("...") metinlerini toplar
                                           -> rootfs/usr/share/lumanov/dil/sablon.dil
  python3 tools/dil.py durum               her dilin ceviri oranini gosterir
  python3 tools/dil.py guncelle <kod>      <kod>.dil'e eksik metinleri "# EKSIK" olarak ekler
  python3 tools/dil.py kontrol [kod]       ceviri dosyalarini denetler (%s/%d uyumu, bicim)
  python3 tools/dil.py yeni <kod> <Ad>     yeni dil dosyasi olusturur (sablondan)
  python3 tools/dil.py isaretle <c...>     (bir kerelik) arayuz metinlerini _() ile isaretler

Dosya bicimi (UTF-8):
    # yorum
    @kod: en
    @ad: English
    Türkçe kaynak metin => çeviri
    Satır\\nikinci => Line\\nsecond          (\\n, \\t, \\\\ kacislari)
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DIL = os.path.join(ROOT, "rootfs", "usr", "share", "lumanov", "dil")
KAYNAK = ["app", "systemapp", "system/windowserver", "system/libc"]


# ------------------------------------------------------------ C ayrisirma
def c_unescape(s):
    out, i = [], 0
    while i < len(s):
        c = s[i]
        if c == "\\" and i + 1 < len(s):
            n = s[i + 1]
            m = {"n": "\n", "t": "\t", "\\": "\\", '"': '"', "'": "'", "r": "\r", "0": "\0"}
            if n == "x":
                j = i + 2
                h = ""
                while j < len(s) and len(h) < 2 and s[j] in "0123456789abcdefABCDEF":
                    h += s[j]; j += 1
                out.append(chr(int(h, 16))); i = j; continue
            if n in "01234567" and n != "0":
                j = i + 1; o = ""
                while j < len(s) and len(o) < 3 and s[j] in "01234567":
                    o += s[j]; j += 1
                out.append(chr(int(o, 8))); i = j; continue
            out.append(m.get(n, n)); i += 2; continue
        out.append(c); i += 1
    # C kaynagi UTF-8 bayt dizisi: \x kacislari bayt olarak birlestir
    raw = "".join(out)
    try:
        return raw.encode("latin-1").decode("utf-8")
    except (UnicodeEncodeError, UnicodeDecodeError):
        return raw


def dil_escape(s):
    return s.replace("\\", "\\\\").replace("\n", "\\n").replace("\t", "\\t")


def dil_unescape(s):
    out, i = [], 0
    while i < len(s):
        if s[i] == "\\" and i + 1 < len(s):
            n = s[i + 1]
            out.append({"n": "\n", "t": "\t"}.get(n, n)); i += 2
        else:
            out.append(s[i]); i += 1
    return "".join(out)


def tokens(src):
    """(tur, metin, bas, son): tur = 'str' | 'com' | 'chr' | 'pp' | 'code'"""
    i, n = 0, len(src)
    while i < n:
        c = src[i]
        if src.startswith("//", i):
            j = src.find("\n", i); j = n if j < 0 else j
            yield ("com", src[i:j], i, j); i = j
        elif src.startswith("/*", i):
            j = src.find("*/", i + 2); j = n if j < 0 else j + 2
            yield ("com", src[i:j], i, j); i = j
        elif c == '"':
            j = i + 1
            while j < n and src[j] != '"':
                j += 2 if src[j] == "\\" else 1
            yield ("str", src[i + 1:j], i, j + 1); i = j + 1
        elif c == "'":
            j = i + 1
            while j < n and src[j] != "'":
                j += 2 if src[j] == "\\" else 1
            yield ("chr", src[i:j + 1], i, j + 1); i = j + 1
        elif c == "#" and (i == 0 or src[src.rfind("\n", 0, i) + 1:i].strip() == ""):
            j = i
            while True:
                e = src.find("\n", j); e = n if e < 0 else e
                if src[e - 1:e] == "\\": j = e + 1; continue
                break
            yield ("pp", src[i:e], i, e); i = e
        else:
            yield ("code", c, i, i + 1); i += 1


def marked_strings(src):
    """_("...") ve N_("...") icindeki (birlesik) metinler"""
    out = []
    toks = list(tokens(src))
    for k, t in enumerate(toks):
        if t[0] != "str":
            continue
        # geriye: bosluk -> '(' -> 'N_' ya da '_'
        j = t[2] - 1
        while j >= 0 and src[j] in " \t\n": j -= 1
        if j < 0 or src[j] != "(":
            continue
        e = j - 1
        while e >= 0 and src[e] in " \t": e -= 1
        b = e
        while b >= 0 and (src[b].isalnum() or src[b] == "_"): b -= 1
        name = src[b + 1:e + 1]
        if name not in ("_", "N_"):
            continue
        # ardisik literalleri birlestir
        parts = [t[1]]
        m = k + 1
        while m < len(toks):
            tt = toks[m]
            if tt[0] == "code" and tt[1] in " \t\n": m += 1; continue
            if tt[0] == "str": parts.append(tt[1]); m += 1; continue
            break
        if m < len(toks) and toks[m][0] == "code" and toks[m][1] == ")":
            out.append(c_unescape("".join(parts)))
        # ardinda makro varsa (or. LUM_VERSION) anahtar cikarilamaz: atlanir
    return out


def kaynak_dosyalar():
    for d in KAYNAK:
        for kok, _, fs in os.walk(os.path.join(ROOT, d)):
            for f in sorted(fs):
                if f.endswith((".c", ".h")):
                    yield os.path.join(kok, f)


def cikar_hepsi():
    seen, order = {}, []
    for p in kaynak_dosyalar():
        src = open(p, encoding="utf-8", errors="replace").read()
        for s in marked_strings(src):
            if s not in seen:
                seen[s] = os.path.relpath(p, ROOT)
                order.append(s)
    return order, seen


def oku_dil(path):
    meta, pairs = {}, {}
    if not os.path.exists(path):
        return meta, pairs
    for line in open(path, encoding="utf-8"):
        line = line.rstrip("\n").rstrip("\r")
        if not line or line.startswith("#"):
            continue
        if line.startswith("@") and " => " not in line:
            k, _, v = line[1:].partition(":")
            meta[k.strip()] = v.strip(); continue
        if " => " in line:
            k, _, v = line.partition(" => ")
            pairs[dil_unescape(k)] = dil_unescape(v)
    return meta, pairs


def diller():
    if not os.path.isdir(DIL):
        return []
    return sorted(f[:-4] for f in os.listdir(DIL) if f.endswith(".dil") and f != "sablon.dil")


# ------------------------------------------------------------ komutlar
def cmd_cikar():
    order, where = cikar_hepsi()
    os.makedirs(DIL, exist_ok=True)
    with open(os.path.join(DIL, "sablon.dil"), "w", encoding="utf-8") as f:
        f.write("# LumanovOS ceviri sablonu - tools/dil.py cikar ile uretilir, elle duzenlenmez.\n")
        f.write("# Yeni dil: python3 tools/dil.py yeni <kod> <Ad>\n@kod: sablon\n@ad: Sablon\n")
        last = None
        for s in order:
            if where[s] != last:
                f.write("\n# %s\n" % where[s]); last = where[s]
            f.write("%s => \n" % dil_escape(s))
    print("  DIL  sablon.dil: %d metin" % len(order))


def cmd_durum():
    order, _ = cikar_hepsi()
    print("%d kaynak metin" % len(order))
    for k in diller():
        meta, pairs = oku_dil(os.path.join(DIL, k + ".dil"))
        done = sum(1 for s in order if pairs.get(s))
        print("  %-6s %-20s %5d / %d  (%%%d)" % (k, meta.get("ad", "?"), done, len(order), done * 100 // max(1, len(order))))


FMT = re.compile(r"%[-+ #0]*\*?\d*(?:\.\*|\.\d+)?(?:hh|h|ll|l|z)?[diouxXcspf%]")


def cmd_kontrol(only=None):
    order, _ = cikar_hepsi()
    src = set(order)
    bad = 0
    for k in diller():
        if only and k != only:
            continue
        meta, pairs = oku_dil(os.path.join(DIL, k + ".dil"))
        if meta.get("kod") != k:
            print("%s.dil: @kod '%s' dosya adiyla ayni olmali" % (k, meta.get("kod"))); bad += 1
        for s, t in pairs.items():
            if FMT.findall(s) != FMT.findall(t):
                print("%s: bicim belirtecleri uyusmuyor:\n    %r\n    %r" % (k, s, t)); bad += 1
        stale = [s for s in pairs if s not in src]
        if stale:
            print("%s: kaynakta artik olmayan %d metin (silinebilir)" % (k, len(stale)))
    print("kontrol: %d sorun" % bad)
    return bad


def cmd_guncelle(kod):
    path = os.path.join(DIL, kod + ".dil")
    meta, pairs = oku_dil(path)
    order, where = cikar_hepsi()
    eksik = [s for s in order if s not in pairs]
    if not eksik:
        print("%s: eksik yok" % kod); return
    with open(path, "a", encoding="utf-8") as f:
        f.write("\n# EKSIK (tools/dil.py guncelle)\n")
        for s in eksik:
            f.write("%s => \n" % dil_escape(s))
    print("%s: %d eksik metin eklendi" % (kod, len(eksik)))


def cmd_yeni(kod, ad):
    path = os.path.join(DIL, kod + ".dil")
    if os.path.exists(path):
        sys.exit("%s zaten var" % path)
    order, where = cikar_hepsi()
    with open(path, "w", encoding="utf-8") as f:
        f.write("# LumanovOS - %s ceviri dosyasi\n@kod: %s\n@ad: %s\n" % (ad, kod, ad))
        last = None
        for s in order:
            if where[s] != last:
                f.write("\n# %s\n" % where[s]); last = where[s]
            f.write("%s => \n" % dil_escape(s))
    print("%s olusturuldu (%d metin): '=>' sagini doldur" % (path, len(order)))


# ------------------------------------------------------------ isaretle (bir kerelik)
TR = re.compile(r"[çğıöşüÇĞİÖŞÜâîû…—•]")
SKIP_CALLS = ("strcmp", "strncmp", "printf", "dprintf", "open", "stat", "spawn", "cget", "cset", "cseti", "cgeti",
              "readdir", "mkdir", "unlink", "chdir", "has_ext", "conf_", "user_", "wm_ctl_str", "fopen", "strstr",
              "lx_", "kprintf", "sysctl", "codec_", "N_", "_", "L", "port_", "chmod", "rename", "clone", "num_after",
              "getenv", "setenv", "execve", "find_", "load_", "strchr", "strrchr", "write")


def ui_like(s):
    if not re.search(r"[A-Za-zÇĞİÖŞÜçğıöşü]{2,}", s):
        return False
    if s.startswith(("/", "[", "#", "\\033", "http", "file:", "-", ".")) or "\\033" in s:
        return False
    if re.fullmatch(r"[a-z0-9_.\-]+", s) or re.fullmatch(r"[A-Z0-9_]+", s):
        return False
    if "=" in s and " " not in s:
        return False
    return bool(TR.search(s) or " " in s.strip() or re.match(r"[A-ZÇĞİÖŞÜ][a-zçğıöşü]", s))


def isaretle(path):
    src = open(path, encoding="utf-8").read()
    toks = list(tokens(src))
    edits = []                      # (bas, son, onek)
    depth, stack = 0, []            # her '{' icin: ilklendirici mi, static/dosya kapsami mi
    k = 0
    n_n, n_u = 0, 0
    while k < len(toks):
        t = toks[k]
        if t[0] == "code":
            if t[1] == "{":
                j = t[2] - 1
                while j >= 0 and src[j] in " \t\n": j -= 1
                init = j >= 0 and (src[j] == "=" or (src[j] in ",{" and stack and stack[-1][0]))
                if init:
                    if src[j] == "=":
                        ls = src.rfind(";", 0, j); lb = src.rfind("{", 0, j); lc = src.rfind("}", 0, j)
                        decl = src[max(ls, lb, lc) + 1:j]
                        static = "static" in decl or depth == 0
                    else:
                        static = stack[-1][1]
                else:
                    static = False
                stack.append((init, static)); depth += 1
            elif t[1] == "}":
                if stack: stack.pop()
                depth -= 1
            k += 1; continue
        if t[0] != "str":
            k += 1; continue
        # ardisik literal dizisi
        m, parts, end, macro = k, [], t[3], False
        while m < len(toks):
            tt = toks[m]
            if tt[0] == "str": parts.append(tt[1]); end = tt[3]; m += 1; continue
            if tt[0] == "code" and tt[1] in " \t\n": m += 1; continue
            if tt[0] == "code" and (tt[1].isalpha() or tt[1] == "_"):
                # makro (or. LUM_VERSION) ardindan yine literal mi?
                q = tt[2]
                while q < len(src) and (src[q].isalnum() or src[q] == "_"): q += 1
                r = q
                while r < len(src) and src[r] in " \t\n": r += 1
                if r < len(src) and src[r] == '"' and parts:
                    macro = True; break
            break
        text = "".join(parts)
        # cagri baglami
        j = t[2] - 1
        while j >= 0 and src[j] in " \t\n": j -= 1
        call = ""
        if src[j] in "(,":
            depth_p, q = 0, j
            while q >= 0:
                ch = src[q]
                if ch == ")": depth_p += 1
                elif ch == "(":
                    if depth_p == 0: break
                    depth_p -= 1
                elif ch in ";{}": q = -1; break
                q -= 1
            if q >= 0:
                e = q - 1
                while e >= 0 and src[e] in " \t": e -= 1
                b = e
                while b >= 0 and (src[b].isalnum() or src[b] == "_"): b -= 1
                call = src[b + 1:e + 1]
        line = src[src.rfind("\n", 0, t[2]) + 1:src.find("\n", t[2])]
        skip = (macro or not ui_like(c_unescape(text)) or line.lstrip().startswith("#")
                or any(call == c or (c.endswith("_") and call.startswith(c)) for c in SKIP_CALLS)
                or "sizeof" in src[max(0, t[2] - 8):t[2]])
        if not skip:
            init_static = stack and stack[-1][0] and stack[-1][1]
            if init_static:
                edits.append((t[2], end, "N_")); n_n += 1
            else:
                edits.append((t[2], end, "_")); n_u += 1
        k = m if m > k else k + 1
    for b, e, pre in reversed(edits):
        src = src[:b] + pre + "(" + src[b:e] + ")" + src[e:]
    open(path, "w", encoding="utf-8").write(src)
    print("  %-40s _(): %3d   N_(): %3d" % (os.path.relpath(path, ROOT), n_u, n_n))


def main():
    a = sys.argv[1:]
    if not a:
        print(__doc__); return
    c = a[0]
    if c == "cikar": cmd_cikar()
    elif c == "durum": cmd_durum()
    elif c == "kontrol": sys.exit(1 if cmd_kontrol(a[1] if len(a) > 1 else None) else 0)
    elif c == "guncelle" and len(a) == 2: cmd_guncelle(a[1])
    elif c == "yeni" and len(a) == 3: cmd_yeni(a[1], a[2])
    elif c == "isaretle": [isaretle(p) for p in a[1:]]
    else: print(__doc__)


if __name__ == "__main__":
    main()
