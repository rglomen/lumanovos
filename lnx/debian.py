#!/usr/bin/env python3
"""LumanovOS kok dosya sistemi: Debian 13 (trixie) kullanici alani + apt + Brave + VSCodium.

Kullanim:
  python3 lnx/debian.py cozumle   paket listelerinden bagimliliklari cozer, surumleri ve SHA-256
                                  degerlerini tools/debian-paketler.txt kilit dosyasina yazar
  python3 lnx/debian.py indir     kilit dosyasindaki paketleri indirir ve dogrular (tools/.debian-cache/deb)

Paketler macOS'ta yalnizca indirilir; hicbiri bu bilgisayarda calistirilmaz. Kurulum (dpkg,
paket betikleri, locale-gen, squashfs) QEMU'da Debian cekirdegiyle acilan bir sanal makinede
yapilir: lnx/kokfs.py.
"""
import gzip
import hashlib
import lzma
import os
import re
import sys
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CACHE = os.path.join(ROOT, "tools", ".debian-cache")
DEBS = os.path.join(CACHE, "deb")
KILIT = os.path.join(ROOT, "tools", "debian-paketler.txt")

DEBIAN = "https://deb.debian.org/debian/"
GUVENLIK = "https://deb.debian.org/debian-security/"
BRAVE = "https://brave-browser-apt-release.s3.brave.com/"
VSCODIUM = "https://download.vscodium.com/debs/"     # VS Code'un acik kaynak (MIT) derlemesi: dagitilabilir
# (kaynak adi, depo koku, Packages dosyasi). Ayni paket birden fazla yerde varsa en yuksek surum secilir.
KAYNAKLAR = [
    ("debian", DEBIAN, "dists/trixie/main/binary-amd64/Packages.xz"),
    ("debian", DEBIAN, "dists/trixie-updates/main/binary-amd64/Packages.xz"),
    ("guvenlik", GUVENLIK, "dists/trixie-security/main/binary-amd64/Packages.xz"),
    ("brave", BRAVE, "dists/stable/main/binary-amd64/Packages"),
    ("vscodium", VSCODIUM, "dists/vscodium/main/binary-amd64/Packages"),
]
# apt anahtarlari (kurulu sistemde apt update icin); SHA-256 kilit dosyasinda
ANAHTARLAR = [
    ("brave-browser-archive-keyring.gpg", BRAVE + "brave-browser-archive-keyring.gpg"),
    ("vscodium-archive-keyring.asc", "https://gitlab.com/paulcarroty/vscodium-deb-rpm-repo/raw/master/pub.gpg"),
]

# Priority: required paketlerin ustune kurulanlar (onerilenler kurulmaz; kullanici apt ile istedigini kurar)
PAKETLER = """
    apt apt-utils ca-certificates gpgv debian-archive-keyring sudo passwd adduser locales tzdata
    bash-completion less nano wget curl file xz-utils zstd unzip procps psmisc
    kmod udev iproute2 iputils-ping netbase ifupdown- wpasupplicant iw wireless-regdb rfkill
    util-linux mount e2fsprogs dosfstools fdisk squashfs-tools
    dbus dbus-x11 xdg-utils desktop-file-utils shared-mime-info hicolor-icon-theme adwaita-icon-theme
    fontconfig fonts-dejavu-core fonts-liberation fonts-noto-core fonts-noto-color-emoji
    libgtk-3-0t64 libnotify4 libsecret-1-0 libxss1 libasound2t64 libu2f-udev
    brave-browser codium
""".split()
# hic kurulmayacaklar (alternatif bagimliliklarda digeri secilir)
YASAK = {"systemd", "systemd-sysv", "init", "sysvinit-core", "runit-init", "libpam-systemd", "ifupdown"}


def fetch(url):
    req = urllib.request.Request(url, headers={"User-Agent": "lumanovos-build"})
    with urllib.request.urlopen(req, timeout=600) as r:
        return r.read()


# ---- dpkg surum karsilastirmasi (deb-version(7))
def _order(c):
    if c == "~":
        return -1
    if c.isdigit():
        return 0
    if c.isalpha():
        return ord(c)
    return ord(c) + 256


def _cmp_part(a, b):
    i = j = 0
    while i < len(a) or j < len(b):
        diff = 0
        while (i < len(a) and not a[i].isdigit()) or (j < len(b) and not b[j].isdigit()):
            ac = _order(a[i]) if i < len(a) else 0
            bc = _order(b[j]) if j < len(b) else 0
            if ac != bc:
                return ac - bc
            i += 1
            j += 1
        while i < len(a) and a[i] == "0":
            i += 1
        while j < len(b) and b[j] == "0":
            j += 1
        while i < len(a) and a[i].isdigit() and j < len(b) and b[j].isdigit():
            if not diff:
                diff = ord(a[i]) - ord(b[j])
            i += 1
            j += 1
        if i < len(a) and a[i].isdigit():
            return 1
        if j < len(b) and b[j].isdigit():
            return -1
        if diff:
            return diff
    return 0


def vcmp(a, b):
    def split(v):
        e, _, r = v.partition(":") if ":" in v else ("0", "", v)
        up, _, rev = r.rpartition("-") if "-" in r else (r, "", "0")
        return int(e), up, rev
    ea, ua, ra = split(a)
    eb, ub, rb = split(b)
    if ea != eb:
        return ea - eb
    return _cmp_part(ua, ub) or _cmp_part(ra, rb)


def paket_listesi():
    """tum kaynaklardaki paketler: ad -> en yuksek surumlu kayit (+ Provides dizini)"""
    os.makedirs(CACHE, exist_ok=True)
    pk, prov = {}, {}
    for kaynak, kok, yol in KAYNAKLAR:
        data = fetch(kok + yol)
        if yol.endswith(".xz"):
            data = lzma.decompress(data)
        elif yol.endswith(".gz"):
            data = gzip.decompress(data)
        for blok in data.decode("utf-8", "replace").split("\n\n"):
            cur = {}
            key = None
            for line in blok.split("\n"):
                if not line:
                    continue
                if line[0] in " \t":
                    if key:
                        cur[key] += "\n" + line
                    continue
                key, _, v = line.partition(":")
                cur[key] = v.strip()
            if "Package" not in cur or cur.get("Architecture") not in ("amd64", "all"):
                continue
            cur["_url"] = kok + cur["Filename"]
            cur["_kaynak"] = kaynak
            ad = cur["Package"]
            if ad not in pk or vcmp(cur["Version"], pk[ad]["Version"]) > 0:
                pk[ad] = cur
    for ad, p in pk.items():
        for pr in p.get("Provides", "").split(","):
            pr = pr.strip().split(" ")[0]
            if pr:
                prov.setdefault(pr, []).append(ad)
    return pk, prov


def cozumle():
    pk, prov = paket_listesi()
    secili = []
    secset = set()

    def adaylar(ad):
        if ad in pk:
            return [ad]
        return sorted(prov.get(ad, []))

    def ekle(ad, neden):
        if ad in secset:
            return
        if ad not in pk:
            raise SystemExit("paket bulunamadi: %s (%s)" % (ad, neden))
        secset.add(ad)
        secili.append(ad)
        p = pk[ad]
        for alan in ("Pre-Depends", "Depends"):
            for clause in p.get(alan, "").split(","):
                clause = clause.strip()
                if not clause:
                    continue
                alts = [re.sub(r"\s*\(.*?\)", "", a).strip().split(":")[0] for a in clause.split("|")]
                alts = [a for a in alts if a not in YASAK]
                # once zaten secilmis olan ya da onu saglayan secenek
                sec = None
                for a in alts:
                    if a in secset or any(x in secset for x in prov.get(a, [])):
                        sec = "hazir"
                        break
                if sec:
                    continue
                for a in alts:
                    c = [x for x in adaylar(a) if x not in YASAK]
                    if c:
                        sec = c[0]
                        break
                if not sec:
                    raise SystemExit("bagimlilik cozulemedi: %s -> %s" % (ad, clause))
                ekle(sec, ad)

    temel = sorted(a for a, p in pk.items() if p.get("Priority") == "required" and p["_kaynak"] != "brave"
                   and p["_kaynak"] != "vscodium")
    for a in temel:
        ekle(a, "required")
    temel_kume = set(secili)            # zorunlu paketler + bagimliliklari: dpkg'den once acilir
    for a in PAKETLER:
        if a.endswith("-"):
            continue
        ekle(a, "liste")
    toplam = 0
    with open(KILIT, "w") as f:
        f.write("# LumanovOS kok dosya sistemi paketleri (python3 lnx/debian.py cozumle ile uretilir)\n")
        f.write("# ad surum boyut sha256 url  -  'temel' isaretliler Priority: required (once kurulur)\n")
        for ad in sorted(secili):
            p = pk[ad]
            toplam += int(p["Size"])
            f.write("%s %s %s %s %s%s\n" % (ad, p["Version"], p["Size"], p["SHA256"], p["_url"],
                                            " temel" if ad in temel_kume else ""))
        for ad, url in ANAHTARLAR:
            data = fetch(url)
            f.write("@anahtar %s %d %s %s\n" % (ad, len(data), hashlib.sha256(data).hexdigest(), url))
    print("  %d paket, %d MB indirilecek -> %s" % (len(secili), toplam >> 20, os.path.relpath(KILIT, ROOT)))


def kilit_oku():
    paketler, anahtarlar = [], []
    for line in open(KILIT):
        if line.startswith("#") or not line.strip():
            continue
        f = line.split()
        if f[0] == "@anahtar":
            anahtarlar.append({"ad": f[1], "boyut": int(f[2]), "sha256": f[3], "url": f[4]})
        else:
            paketler.append({"ad": f[0], "surum": f[1], "boyut": int(f[2]), "sha256": f[3], "url": f[4],
                             "temel": len(f) > 5 and f[5] == "temel", "dosya": os.path.basename(f[4])})
    return paketler, anahtarlar


def indir():
    if not os.path.exists(KILIT):
        cozumle()
    paketler, anahtarlar = kilit_oku()
    os.makedirs(DEBS, exist_ok=True)
    eksik = [p for p in paketler if not os.path.exists(os.path.join(DEBS, p["dosya"]))]
    toplam = sum(p["boyut"] for p in eksik)
    if eksik:
        print("  %d paket indiriliyor (%d MB)" % (len(eksik), toplam >> 20))
    for i, p in enumerate(eksik):
        hedef = os.path.join(DEBS, p["dosya"])
        try:
            try:
                data = fetch(p["url"])
            except Exception:
                # VSCodium deposu yalnizca son surumu tutar: eski surum GitHub surumlerinde durur
                if not p["url"].startswith(VSCODIUM):
                    raise
                data = fetch("https://github.com/VSCodium/vscodium/releases/download/%s/%s" % (p["surum"], p["dosya"]))
        except Exception as e:
            raise SystemExit("indirilemedi: %s (%s): %s\n  depoda daha yeni surum olabilir: "
                             "python3 lnx/debian.py cozumle" % (p["ad"], p["url"], e))
        if hashlib.sha256(data).hexdigest() != p["sha256"]:
            raise SystemExit("SHA-256 tutmuyor: %s" % p["url"])
        open(hedef + ".tmp", "wb").write(data)
        os.replace(hedef + ".tmp", hedef)
        if p["boyut"] > 20 << 20 or (i + 1) % 50 == 0:
            print("    %d/%d %s" % (i + 1, len(eksik), p["ad"]))
    for a in anahtarlar:
        hedef = os.path.join(DEBS, a["ad"])
        if not os.path.exists(hedef):
            data = fetch(a["url"])
            if hashlib.sha256(data).hexdigest() != a["sha256"]:
                raise SystemExit("SHA-256 tutmuyor: %s" % a["url"])
            open(hedef, "wb").write(data)
    # her derlemede dogrula (bozuk / degistirilmis dosya)
    for p in paketler:
        h = hashlib.sha256(open(os.path.join(DEBS, p["dosya"]), "rb").read()).hexdigest()
        if h != p["sha256"]:
            os.remove(os.path.join(DEBS, p["dosya"]))
            raise SystemExit("SHA-256 tutmuyor (silindi, yeniden calistirin): %s" % p["dosya"])
    return paketler, anahtarlar


if __name__ == "__main__":
    komut = sys.argv[1] if len(sys.argv) > 1 else "indir"
    if komut == "cozumle":
        cozumle()
    elif komut == "indir":
        p, _ = indir()
        print("  %d paket hazir (%d MB)" % (len(p), sum(x["boyut"] for x in p) >> 20))
    else:
        raise SystemExit(__doc__)
