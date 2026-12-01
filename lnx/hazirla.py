#!/usr/bin/env python3
"""LumanovOS Linux tabani: Debian 13 (trixie) cekirdegi + busybox + bizim kullanici alanimiz.

Kullanim: python3 lnx/hazirla.py [ek_dosya_dizini]      (make lnx)

Cekirdek DERLENMEZ: Debian'in hazir cekirdegi (tum suruculer modul olarak) kullanilir.
Bu betik macOS'ta da calisir; Linux sanal makinesi gerekmez:
  1. Debian paket dizininden linux-image-amd64 ve busybox-static paketlerini bulur, indirir
     (tools/.debian-cache), .deb (ar + tar.xz) arsivlerini acar.
  2. depmod'un isini yapar: her .ko.xz modulunun .modinfo bolumunden bagimliliklari ve
     donanim takma adlarini (alias) okuyup modules.dep / modules.alias uretir.
  3. build/lnx/vmlinuz ve build/lnx/initrd.img (cpio newc + gzip) yazar.
     initrd icinde: /init (lnx/init), busybox, tum moduller, ek_dosya_dizini (orn. bizim
     goruntu sunucumuz ve uygulamalar) varsa onun icerigi.
"""
import fnmatch
import gzip
import io
import lzma
import os
import shutil
import stat
import struct
import sys
import tarfile
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MIRROR = "https://deb.debian.org/debian/"
SUITE = "trixie"
CACHE = os.path.join(ROOT, "tools", ".debian-cache")
OUT = os.path.join(ROOT, "build", "lnx")
# masaustu/dizustu icin gereksiz buyuk surucu gruplari (initrd'yi kucultur)
SKIP_MODULES = ["kernel/drivers/infiniband/*", "kernel/drivers/comedi/*", "kernel/drivers/staging/*",
                "kernel/drivers/iio/*", "kernel/drivers/mtd/*", "kernel/drivers/isdn/*",
                "kernel/drivers/net/can/*", "kernel/net/can/*", "kernel/drivers/net/hamradio/*",
                "kernel/drivers/media/dvb-frontends/*", "kernel/drivers/media/tuners/*",
                "kernel/drivers/media/usb/dvb-usb*", "kernel/drivers/net/ethernet/mellanox/*",
                "kernel/drivers/net/ethernet/chelsio/*", "kernel/drivers/scsi/qla2xxx/*",
                "kernel/drivers/scsi/lpfc/*", "kernel/drivers/scsi/mpi3mr/*", "kernel/fs/ocfs2/*",
                "kernel/fs/gfs2/*", "kernel/net/ceph/*", "kernel/fs/ceph/*", "kernel/drivers/gpu/drm/nouveau/*"]


def fetch(url):
    req = urllib.request.Request(url, headers={"User-Agent": "lumanovos-build"})
    with urllib.request.urlopen(req, timeout=300) as r:
        return r.read()


def packages():
    path = os.path.join(CACHE, "Packages-" + SUITE)
    if not os.path.exists(path):
        data = lzma.decompress(fetch("%sdists/%s/main/binary-amd64/Packages.xz" % (MIRROR, SUITE)))
        open(path, "wb").write(data)
    pk, cur = {}, {}
    for line in open(path, encoding="utf-8", errors="replace"):
        if not line.strip():
            if "Package" in cur:
                pk.setdefault(cur["Package"], cur)
            cur = {}
        elif line[0] not in " \t":
            k, _, v = line.partition(":")
            cur[k] = v.strip()
    return pk


def get_deb(pk, name):
    p = pk[name]
    fn = os.path.join(CACHE, os.path.basename(p["Filename"]))
    if not os.path.exists(fn):
        print("  indir %s %s (%d MB)" % (name, p["Version"], int(p["Size"]) >> 20))
        data = fetch(MIRROR + p["Filename"])
        open(fn + ".tmp", "wb").write(data)
        os.replace(fn + ".tmp", fn)
    return fn


def deb_members(path):
    """ar arsivi: (ad, veri) listesi"""
    d = open(path, "rb").read()
    assert d[:8] == b"!<arch>\n", path
    pos, out = 8, []
    while pos + 60 <= len(d):
        name = d[pos:pos + 16].decode().strip().rstrip("/")
        size = int(d[pos + 48:pos + 58])
        out.append((name, d[pos + 60:pos + 60 + size]))
        pos += 60 + size + (size & 1)
    return out


def deb_extract(path, dest):
    for name, data in deb_members(path):
        if name.startswith("data.tar"):
            with tarfile.open(fileobj=io.BytesIO(data)) as t:
                for m in t.getmembers():
                    n = os.path.normpath(m.name).lstrip("./")
                    if not n or n.startswith(".."):
                        continue
                    out = os.path.join(dest, n)
                    if m.isdir():
                        os.makedirs(out, exist_ok=True)
                    elif m.isfile():
                        os.makedirs(os.path.dirname(out), exist_ok=True)
                        with t.extractfile(m) as s, open(out, "wb") as f:
                            shutil.copyfileobj(s, f)
                    elif m.issym():
                        os.makedirs(os.path.dirname(out), exist_ok=True)
                        if os.path.lexists(out):
                            os.remove(out)
                        os.symlink(m.linkname, out)


def modinfo(data):
    """ELF64 .ko icindeki .modinfo anahtarlari"""
    shoff = struct.unpack_from("<Q", data, 0x28)[0]
    shent, shnum, shstr = struct.unpack_from("<HHH", data, 0x3A)
    def sh(i):
        return struct.unpack_from("<IIQQQQ", data, shoff + i * shent)
    stroff = sh(shstr)[4]
    info = {}
    for i in range(shnum):
        nm, _, _, _, off, size = sh(i)
        end = data.index(b"\0", stroff + nm)
        if data[stroff + nm:end] == b".modinfo":
            for kv in data[off:off + size].split(b"\0"):
                if b"=" in kv:
                    k, v = kv.decode(errors="replace").split("=", 1)
                    info.setdefault(k, []).append(v)
    return info


def depmod(moddir):
    """modules.dep ve modules.alias uret (busybox modprobe okur)"""
    mods = {}
    for d, _, fs in os.walk(moddir):
        for f in fs:
            if f.endswith(".ko.xz") or f.endswith(".ko"):
                p = os.path.join(d, f)
                rel = os.path.relpath(p, moddir)
                raw = open(p, "rb").read()
                if f.endswith(".xz"):
                    raw = lzma.decompress(raw)
                name = f.split(".ko")[0].replace("-", "_")
                mods[name] = (rel, modinfo(raw))
    def postorder(name, seen, out):
        """once bagimliliklar, sonra modulun kendisi (yukleme sirasi)"""
        for d in (mods[name][1].get("depends", [""])[0] or "").split(","):
            d = d.replace("-", "_")
            if d and d in mods and d not in seen:
                seen.add(d)
                postorder(d, seen, out)
                out.append(d)
        return out
    with open(os.path.join(moddir, "modules.dep"), "w") as f:
        for name in sorted(mods):
            # depmod bicimi: en temel bagimlilik en sagda (modprobe sagdan sola yukler)
            dl = list(reversed(postorder(name, {name}, [])))
            f.write("%s:%s\n" % (mods[name][0], "".join(" " + mods[d][0] for d in dl)))
    with open(os.path.join(moddir, "modules.alias"), "w") as f:
        for name in sorted(mods):
            for a in mods[name][1].get("alias", []):
                f.write("alias %s %s\n" % (a, name))
    return len(mods)


SETUID = ("bin/sudo",)


def hesap_dosyalari():
    """/etc/passwd, /etc/group, /etc/shadow: root kilitli, yoneticiler sudo grubunda"""
    users = []
    for l in open(os.path.join(ROOT, "rootfs", "etc", "kullanicilar"), encoding="utf-8"):
        f = l.rstrip("\n").split(":")
        if len(f) == 5 and f[0] and not f[0].startswith("#") and int(f[1]) >= 1000:
            users.append((f[0], int(f[1]), f[2], f[3], f[4] == "1"))
    pw = {}
    pp = os.path.join(ROOT, "rootfs", "etc", "parolalar")
    if os.path.exists(pp):
        for l in open(pp, encoding="utf-8"):
            f = l.rstrip("\n").split(":")
            if len(f) == 3:
                pw[f[0]] = "$lum$%s$%s" % (f[1], f[2]) if f[2] else ""
    gun = 20000
    passwd = "root:x:0:0:root:/root:/bin/sh\nnobody:x:65534:65534:nobody:/nonexistent:/usr/sbin/nologin\n"
    shadow = "root:*:%d:0:99999:7:::\nnobody:*:%d:0:99999:7:::\n" % (gun, gun)
    for ad, uid, ev, tam, yon in users:
        passwd += "%s:x:%d:%d:%s,,,:%s:/bin/sh\n" % (ad, uid, uid, tam, ev)
        shadow += "%s:%s:%d:0:99999:7:::\n" % (ad, pw.get(ad, ""), gun)
    hepsi = ",".join(u[0] for u in users)
    yon = ",".join(u[0] for u in users if u[4])
    group = ("root:x:0:\nsudo:x:27:%s\naudio:x:29:%s\nvideo:x:44:%s\nplugdev:x:46:%s\nshadow:x:42:\n"
             "users:x:100:%s\nnetdev:x:108:%s\nnogroup:x:65534:\n") % (yon, hepsi, hepsi, hepsi, hepsi, hepsi)
    for ad, uid, *_ in users:
        group += "%s:x:%d:\n" % (ad, uid)
    return [("passwd", passwd.encode(), 0o644, 0), ("group", group.encode(), 0o644, 0),
            ("shadow", shadow.encode(), 0o640, 42)]


class Cpio:
    def __init__(self):
        self.buf = io.BytesIO()
        self.ino = 1
        self.dirs = set()

    def _hdr(self, name, mode, size, nlink=1, uid=0, gid=0):
        name_b = name.encode() + b"\0"
        h = b"070701" + b"".join(b"%08X" % v for v in (self.ino, mode, uid, gid, nlink, 0, size, 0, 0, 0, 0, len(name_b), 0))
        self.ino += 1
        self.buf.write(h + name_b)
        self.buf.write(b"\0" * ((4 - (len(h) + len(name_b)) % 4) % 4))

    def _data(self, data):
        self.buf.write(data)
        self.buf.write(b"\0" * ((4 - len(data) % 4) % 4))

    def mkdir(self, path):
        parts = path.strip("/").split("/")
        for i in range(1, len(parts) + 1):
            p = "/".join(parts[:i])
            if p and p not in self.dirs:
                self.dirs.add(p)
                self._hdr(p, stat.S_IFDIR | 0o755, 0, 2)

    def file(self, path, data, mode=0o644, uid=0, gid=0):
        path = path.strip("/")
        self.mkdir(os.path.dirname(path))
        self._hdr(path, stat.S_IFREG | mode, len(data), 1, uid, gid)
        self._data(data)

    def symlink(self, path, target):
        path = path.strip("/")
        self.mkdir(os.path.dirname(path))
        t = target.encode()
        self._hdr(path, stat.S_IFLNK | 0o777, len(t))
        self._data(t)

    def tree(self, src, dst="/", skip=()):
        for d, dirs, fs in os.walk(src):
            dirs.sort()
            rel = os.path.relpath(d, src)
            base = os.path.normpath(os.path.join(dst, rel)).strip("/")
            if base and base != ".":
                self.mkdir(base)
            for f in sorted(fs):
                p = os.path.join(d, f)
                target = (base + "/" + f).strip("/") if base != "." else f
                if target in skip:
                    continue
                if os.path.islink(p):
                    self.symlink(target, os.readlink(p))
                else:
                    mode = os.stat(p).st_mode & 0o7777
                    if target in SETUID:
                        mode = 0o4755                   # sudo: root olarak calisir, kendisi yetki denetler
                    self.file(target, open(p, "rb").read(), mode)

    def finish(self):
        self._hdr("TRAILER!!!", 0, 0)
        return self.buf.getvalue()


BUSYBOX_APPLETS = ["sh", "ash", "init", "mount", "umount", "modprobe", "insmod", "lsmod", "rmmod", "mdev", "find",
                   "sort", "cat", "cut", "wc", "ls", "tr", "ip", "udhcpc", "setsid", "cttyhack", "echo", "mkdir",
                   "grep", "sleep", "uname", "poweroff", "reboot", "halt", "dmesg", "chown", "chmod", "hostname",
                   "ps", "top", "free", "df", "du", "vi", "less", "head", "tail", "sed", "awk", "kill", "ln", "cp",
                   "mv", "rm", "ping", "wget", "nc", "lspci", "lsusb", "hexdump", "env", "sync", "date", "clear",
                   "true", "false", "test", "[", "xzcat", "stty", "fbset", "switch_root", "uptime", "touch", "which",
                   "dd", "seq", "mountpoint", "readlink", "basename", "dirname", "tee", "xargs", "blockdev", "stat", "su", "id", "groups", "passwd", "chgrp", "expr",
                   "mkswap", "swapon", "swapoff", "udhcpd", "pidof", "rfkill"]


def vga_font(pk):
    """8x16 yedek bitmap yazi tipi: Debian console-setup-linux paketindeki Uni2-VGA16 (PSF2).
    Unicode tablosundan 0..255 (Latin-1) kod noktalarinin glifleri secilir."""
    try:
        tmp = os.path.join(CACHE, "console-setup")
        if not os.path.exists(os.path.join(tmp, ".tamam")):
            shutil.rmtree(tmp, ignore_errors=True)
            deb_extract(get_deb(pk, "console-setup-linux"), tmp)
            open(os.path.join(tmp, ".tamam"), "w").close()
        data = gzip.decompress(open(os.path.join(tmp, "usr/share/consolefonts/Uni2-VGA16.psf.gz"), "rb").read())
        out = bytearray(4096)
        if data[:2] == b"\x36\x04":                       # PSF1: mod, boy; tablo u16 (FFFE/FFFF)
            mode, gsz = data[2], data[3]
            n = 512 if mode & 1 else 256
            if gsz != 16:
                return None
            glyph = lambda i: data[4 + i * 16:4 + (i + 1) * 16]
            if mode & 2:
                pos = 4 + n * 16
                for gi in range(n):
                    first = True
                    while pos + 2 <= len(data):
                        u = struct.unpack_from("<H", data, pos)[0]
                        pos += 2
                        if u == 0xFFFF:
                            break
                        if u == 0xFFFE:
                            first = False
                        elif first and u < 256:
                            out[u * 16:u * 16 + 16] = glyph(gi)
            else:
                out[:] = data[4:4 + 4096]
            return bytes(out)
        if data[:4] != b"\x72\xb5\x4a\x86":
            return None
        _, _, hs, flags, n, gsz, h, w = struct.unpack_from("<8I", data, 0)
        if gsz != 16 or w != 8:
            return None
        glyph = lambda i: data[hs + i * gsz:hs + (i + 1) * gsz]
        if flags & 1:                                      # Unicode tablosu (UTF-8, FE/FF)
            pos = hs + n * gsz
            for gi in range(n):
                end = data.index(b"\xff", pos)
                for ch in data[pos:end].split(b"\xfe")[0].decode("utf-8", "ignore"):
                    if ord(ch) < 256:
                        out[ord(ch) * 16:ord(ch) * 16 + 16] = glyph(gi)
                pos = end + 1
        else:
            out[:] = data[hs:hs + 4096]
        return bytes(out)
    except Exception as e:
        print("  (vga yazi tipi alinamadi: %s)" % e)
    return None


LIMINE_COMMIT = "7a9013f305de0bea1f6310e76e7baba30499fef0"     # v10.x-binary
LIMINE_FILES = ["BOOTX64.EFI", "limine-bios.sys", "limine-bios-cd.bin", "limine-uefi-cd.bin", "limine-bios-hdd.h", "LICENSE"]


def limine_files():
    d = os.path.join(CACHE, "limine-" + LIMINE_COMMIT[:12])
    os.makedirs(d, exist_ok=True)
    for f in LIMINE_FILES:
        p = os.path.join(d, f)
        if not os.path.exists(p):
            print("  indir limine/" + f)
            data = fetch("https://raw.githubusercontent.com/limine-bootloader/limine/%s/%s" % (LIMINE_COMMIT, f))
            open(p + ".tmp", "wb").write(data)
            os.replace(p + ".tmp", p)
    return d


LIMINE_CONF = """# LumanovOS - Limine onyukleyici
# quiet: ekran yazilari gizli; menu icin acilirken (2 sn icinde) bir tusa bas
timeout: 2
quiet: yes
interface_branding: LumanovOS
wallpaper_style: centered

/LumanovOS
    protocol: linux
    path: boot():/boot/vmlinuz
    module_path: boot():/boot/initrd.img
    cmdline: quiet lumanov.ortam={ortam}

/LumanovOS (metin modu, kurtarma kabugu)
    protocol: linux
    path: boot():/boot/vmlinuz
    module_path: boot():/boot/initrd.img
    cmdline: lumanov.kabuk lumanov.ortam={ortam}
"""


# masaustu / dizustu donanim yazilimi (Debian non-free-firmware; dagitilabilir ikili dosyalar)
FIRMWARE_PKGS = ["firmware-iwlwifi", "firmware-realtek", "firmware-mediatek", "firmware-atheros", "firmware-brcm80211",
                 "firmware-intel-graphics", "firmware-amd-graphics", "firmware-misc-nonfree", "firmware-sof-signed",
                 "firmware-intel-sound", "firmware-cirrus", "bluez-firmware"]


def firmware_dir():
    """paketleri indirip acar; sikistirilmamis dosyalari xz'ler (cekirdek .xz firmware yukler)"""
    out = os.path.join(CACHE, "firmware")
    mark = os.path.join(out, ".tamam2-" + str(len(FIRMWARE_PKGS)))
    if os.path.exists(mark):
        return out
    path = os.path.join(CACHE, "Packages-" + SUITE + "-nff")
    if not os.path.exists(path):
        data = lzma.decompress(fetch("%sdists/%s/non-free-firmware/binary-amd64/Packages.xz" % (MIRROR, SUITE)))
        open(path, "wb").write(data)
    pk, cur = {}, {}
    for line in open(path, encoding="utf-8", errors="replace"):
        if not line.strip():
            if "Package" in cur:
                pk.setdefault(cur["Package"], cur)
            cur = {}
        elif line[0] not in " \t":
            k, _, v = line.partition(":")
            cur[k] = v.strip()
    raw = os.path.join(CACHE, "firmware-ham")
    shutil.rmtree(raw, ignore_errors=True)
    for n in FIRMWARE_PKGS:
        deb_extract(get_deb(pk, n), raw)
    shutil.rmtree(out, ignore_errors=True)
    src = os.path.join(raw, "usr/lib/firmware")
    nfiles = 0
    for d, dirs, fs in os.walk(src):
        for f in fs:
            p = os.path.join(d, f)
            rel = os.path.relpath(p, src)
            if not os.path.exists(p):                 # kirik baglanti
                continue
            if len(f) + 3 > 60:                         # uzun adlar (Raspberry Pi kart dosyalari): lum_dirent siniri
                continue
            data = open(p, "rb").read()
            if f.endswith((".xz", ".zst")):
                dst = os.path.join(out, rel)
            else:
                dst = os.path.join(out, rel + ".xz")
                data = lzma.compress(data, format=lzma.FORMAT_XZ, check=lzma.CHECK_CRC32, preset=6)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            open(dst, "wb").write(data)
            nfiles += 1
    shutil.rmtree(raw, ignore_errors=True)
    open(mark, "w").close()
    print("  firmware: %d dosya" % nfiles)
    return out


def iso_kok(kok, lim):
    """ISO icerigi: /boot (cekirdek, initrd, Limine), /EFI, /sistem (Linux kutuphaneleri, Firefox)"""
    shutil.rmtree(kok, ignore_errors=True)
    os.makedirs(os.path.join(kok, "boot/limine"))
    os.makedirs(os.path.join(kok, "EFI/BOOT"))
    shutil.copy(os.path.join(OUT, "vmlinuz"), os.path.join(kok, "boot/vmlinuz"))
    shutil.copy(os.path.join(OUT, "initrd.img"), os.path.join(kok, "boot/initrd.img"))
    for f in ("limine-bios.sys", "limine-bios-cd.bin", "limine-uefi-cd.bin", "LICENSE"):
        shutil.copy(os.path.join(lim, f), os.path.join(kok, "boot/limine", f if f != "LICENSE" else "LICENSE-limine.txt"))
    shutil.copy(os.path.join(lim, "BOOTX64.EFI"), os.path.join(kok, "EFI/BOOT/BOOTX64.EFI"))
    from limine import hdd_image
    open(os.path.join(kok, "boot/limine/limine-bios-hdd.bin"), "wb").write(hdd_image(os.path.join(lim, "limine-bios-hdd.h")))
    conf = LIMINE_CONF.format(ortam="canli")
    ek = os.environ.get("LNX_CMDLINE_EK")                  # test: orn. "console=ttyS0"
    if ek:
        conf = conf.replace("cmdline: ", "cmdline: %s " % ek)
    open(os.path.join(kok, "boot/limine/limine.conf"), "w").write(conf)
    # Linux kullanici alani kutuphaneleri (make linux): /usr altina; /lib zaten /usr/lib
    sis = os.path.join(kok, "sistem")
    os.makedirs(os.path.join(sis, "usr/lib"))
    open(os.path.join(sis, "LUMANOVOS"), "w").write("LumanovOS sistem ortami\n")
    rf = os.path.join(ROOT, "rootfs")
    n = 0
    for line in open(os.path.join(ROOT, "tools/linux-dosyalari.txt")):
        if line.startswith("#") or not line.strip():
            continue
        rel = line.split()[0]
        src = os.path.join(rf, rel)
        if not os.path.exists(src):
            continue
        dst_rel = "usr/lib/" + rel[4:] if rel.startswith("lib/") else "usr/sbin/" + rel[5:] if rel.startswith("sbin/") else rel
        dst = os.path.join(sis, dst_rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copy(src, dst)
        if rel.endswith(".so") or ".so." in rel or "firefox-esr/firefox" in rel or rel.endswith("glxtest") or rel.endswith("vaapitest") \
                or "sbin/" in rel:
            os.chmod(dst, 0o755)
        n += 1
    # donanim yazilimi: /usr/lib/firmware (= /lib/firmware)
    fw = firmware_dir()
    shutil.copytree(fw, os.path.join(sis, "usr/lib/firmware"), ignore=shutil.ignore_patterns(".tamam*"), dirs_exist_ok=True)
    # depoda tutulan Firefox ayarlari ve ICU verisi
    for rel in ("usr/lib/firefox-esr/browser/defaults/preferences/lumanov.js",
                "usr/lib/firefox-esr/distribution/policies.json", "usr/share/icu/74.2/icudt74l.dat"):
        src = os.path.join(rf, rel)
        if os.path.exists(src):
            os.makedirs(os.path.dirname(os.path.join(sis, rel)), exist_ok=True)
            shutil.copy(src, os.path.join(sis, rel))
    return n


def main():
    extra = sys.argv[1] if len(sys.argv) > 1 else None
    make_iso = "--iso" in sys.argv
    if make_iso:
        sys.argv.remove("--iso")
        extra = sys.argv[1] if len(sys.argv) > 1 else None
    os.makedirs(CACHE, exist_ok=True)
    os.makedirs(OUT, exist_ok=True)
    pk = packages()
    kpkg = pk["linux-image-amd64"]["Depends"].split(",")[0].split()[0]
    kver = kpkg[len("linux-image-"):]
    stage = os.path.join(OUT, "paket")
    if not os.path.exists(os.path.join(stage, ".tamam-" + kver)):
        shutil.rmtree(stage, ignore_errors=True)
        for n in (kpkg, "busybox-static"):
            deb_extract(get_deb(pk, n), stage)
        moddir = os.path.join(stage, "usr/lib/modules", kver)
        for d, _, fs in os.walk(moddir):                 # gereksiz surucu gruplarini at
            for f in fs:
                rel = os.path.relpath(os.path.join(d, f), moddir)
                if any(fnmatch.fnmatch(rel, pat) for pat in SKIP_MODULES):
                    os.remove(os.path.join(d, f))
        n = depmod(moddir)
        print("  depmod: %d modul" % n)
        open(os.path.join(stage, ".tamam-" + kver), "w").close()
    shutil.copy(os.path.join(stage, "boot", "vmlinuz-" + kver), os.path.join(OUT, "vmlinuz"))

    c = Cpio()
    for d in ("proc", "sys", "dev", "tmp", "run", "root", "etc", "bin", "sbin", "mnt"):
        c.mkdir(d)
    # busybox /usr/bin'de: /bin bizim programlarimiz (sh, ls, ... ayni adlar)
    c.file("usr/bin/busybox", open(os.path.join(stage, "usr/bin/busybox"), "rb").read(), 0o755)
    for a in BUSYBOX_APPLETS:
        c.symlink("usr/bin/" + a, "busybox")
    c.symlink("sbin/mdev", "../usr/bin/busybox")
    c.symlink("sbin/findfs", "../usr/bin/busybox")
    c.symlink("sbin/mke2fs", "../usr/bin/busybox")
    c.symlink("sbin/mkdosfs", "../usr/bin/busybox")
    c.symlink("sbin/losetup", "../usr/bin/busybox")
    c.symlink("sbin/fdisk", "../usr/bin/busybox")
    c.symlink("sbin/modprobe", "../usr/bin/busybox")
    c.symlink("lib", "usr/lib")
    c.tree(os.path.join(stage, "usr/lib/modules"), "usr/lib/modules")
    c.file("init", open(os.path.join(ROOT, "lnx", "init"), "rb").read(), 0o755)
    c.file("etc/udhcpc.sh", open(os.path.join(ROOT, "lnx", "udhcpc.sh"), "rb").read(), 0o755)
    c.file("etc/oturum.sh", open(os.path.join(ROOT, "lnx", "oturum.sh"), "rb").read(), 0o755)
    c.file("etc/wifi.sh", open(os.path.join(ROOT, "lnx", "wifi.sh"), "rb").read(), 0o755)
    c.file("etc/wifi-olay.sh", open(os.path.join(ROOT, "lnx", "wifi-olay.sh"), "rb").read(), 0o755)
    c.file("etc/mdev.conf", b"""$MODALIAS=.* 0:0 660 @modprobe -q -b "$MODALIAS"
null 0:0 666
zero 0:0 666
full 0:0 666
random 0:0 666
urandom 0:0 666
tty 0:0 666
ptmx 0:0 666
fuse 0:0 666
kvm 0:0 660
snd/.* 0:29 660
dri/.* 0:44 660
""")
    c.file("etc/profile", b'export PATH=/bin:/usr/bin:/sbin\nPS1="\\u@\\h:\\w\\$ "\n')
    c.file("etc/hostname", b"lumanov\n")
    # bizim sistemimiz: /etc, /home, yazi tipleri (rootfs/), programlar (ek dizin)
    # kullanicilar: standart Linux dosyalari (rootfs/etc/kullanicilar + parolalar'dan uretilir)
    for name, data, mode, gid in hesap_dosyalari():
        c.file("etc/" + name, data, mode, 0, gid)
    c._hdr("root", stat.S_IFDIR | 0o700, 0, 2)
    c.dirs.add("root")
    c.tree(os.path.join(ROOT, "rootfs", "etc"), "etc", skip=("etc/kullanicilar", "etc/parolalar"))
    c.tree(os.path.join(ROOT, "rootfs", "home"), "home")
    c.tree(os.path.join(ROOT, "rootfs", "usr/share/fonts"), "usr/share/fonts")
    c.tree(os.path.join(ROOT, "rootfs", "usr/share/lumanov"), "usr/share/lumanov")    # dil dosyalari
    font = vga_font(pk)
    if font:
        c.file("usr/share/lumanov/vgafont.bin", font)
    else:
        print("  UYARI: vgafont.bin uretilemedi")
    if extra and os.path.isdir(extra):
        c.tree(extra, "/")
    data = c.finish()
    with open(os.path.join(OUT, "initrd.img"), "wb") as f:
        f.write(gzip.compress(data, 6))
    print("  LNX  build/lnx/vmlinuz (%s, %d MB) + initrd.img (%d MB)" % (
        kver, os.path.getsize(os.path.join(OUT, "vmlinuz")) >> 20, os.path.getsize(os.path.join(OUT, "initrd.img")) >> 20))
    if make_iso:
        lim = limine_files()
        kok = os.path.join(OUT, "iso-kok")
        n = iso_kok(kok, lim)
        sys.path.insert(0, os.path.join(ROOT, "lnx"))
        from iso import iso_yaz
        out = os.path.join(ROOT, "build", "LumanovOS-linux.iso")
        size = iso_yaz(out, kok, "boot/limine/limine-bios-cd.bin", "boot/limine/limine-uefi-cd.bin",
                       os.path.join(lim, "limine-bios-hdd.h"))
        print("  ISO  build/LumanovOS-linux.iso (%d MB, BIOS + UEFI, %d Linux dosyasi)" % (size >> 20, n))


if __name__ == "__main__":
    main()
