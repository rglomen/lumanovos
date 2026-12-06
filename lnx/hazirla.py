#!/usr/bin/env python3
"""LumanovOS Linux tabani: Debian 13 (trixie) cekirdegi + Debian kok sistemi + bizim masaustumuz.

Kullanim: python3 lnx/hazirla.py [--iso] [ek_dosya_dizini]      (make lnx / make lnx-iso)

Acilis iki asamalidir: initramfs (busybox, lnx/init) acilis ortamini bulur, Debian kok sistemini
(lumanov.sfs: apt, Brave, VSCodium; lnx/kokfs.py) LumanovOS katmaniyla (masaustu, uygulamalar)
birlestirip ona gecer (lnx/init2). Kurulu sistemde yazilabilir ust katman veri bolumundedir.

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


# initramfs'te yalnizca kok sistemi bulmak icin gerekenler (gerisi lumanov.sfs icinde, udev yukler)
INITRD_MODULES = ["kernel/drivers/ata/*", "kernel/drivers/scsi/*", "kernel/drivers/nvme/*", "kernel/drivers/usb/*",
                  "kernel/drivers/mmc/*", "kernel/drivers/block/*", "kernel/drivers/virtio/*", "kernel/drivers/cdrom/*",
                  "kernel/drivers/hid/*", "kernel/drivers/input/*", "kernel/drivers/pci/*", "kernel/drivers/md/*",
                  "kernel/drivers/message/*", "kernel/drivers/firmware/*", "kernel/fs/*", "kernel/lib/*",
                  "kernel/crypto/*", "kernel/arch/*"]


def initrd_moduller(moddir, kver):
    out = os.path.join(OUT, "initrd-moduller", kver)
    mark = os.path.join(out, ".tamam")
    if os.path.exists(mark):
        return os.path.dirname(out)
    shutil.rmtree(os.path.dirname(out), ignore_errors=True)
    for d, _, fs in os.walk(moddir):
        for f in fs:
            rel = os.path.relpath(os.path.join(d, f), moddir)
            if f.endswith(".ko.xz") and not any(fnmatch.fnmatch(rel, pat) for pat in INITRD_MODULES):
                continue
            if f.startswith("modules.") and not f.endswith((".builtin", ".order", ".builtin.modinfo")):
                continue
            os.makedirs(os.path.join(out, os.path.dirname(rel)), exist_ok=True)
            shutil.copy(os.path.join(d, f), os.path.join(out, rel))
    n = depmod(out)
    open(mark, "w").close()
    print("  initrd: %d modul" % n)
    return os.path.dirname(out)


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


SETUID = ()


class Cpio:
    def __init__(self):
        self.buf = io.BytesIO()
        self.ino = 1
        self.dirs = set()
        self.dirs_owned = set()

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

    def tree(self, src, dst="/", skip=(), uid=0, gid=0):
        for d, dirs, fs in os.walk(src):
            dirs.sort()
            rel = os.path.relpath(d, src)
            base = os.path.normpath(os.path.join(dst, rel)).strip("/")
            if base and base != ".":
                self.mkdir(base)
                if uid and base not in self.dirs_owned:            # ev dizini: kullaniciya ait klasorler
                    self.dirs_owned.add(base)
                    self._hdr(base, stat.S_IFDIR | 0o755, 0, 2, uid, gid)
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
                    self.file(target, open(p, "rb").read(), mode, uid, gid)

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


def iso_kok(kok, lim, sfs):
    """ISO icerigi: /boot (cekirdek, initrd, Limine), /EFI, /sistem/lumanov.sfs (Debian kok sistemi)"""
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
    # Debian kok sistemi (lnx/kokfs.py): /sistem/lumanov.sfs
    sis = os.path.join(kok, "sistem")
    os.makedirs(sis)
    open(os.path.join(sis, "LUMANOVOS"), "w").write("LumanovOS sistem ortami\n")
    dst = os.path.join(sis, "lumanov.sfs")
    try:
        os.link(sfs, dst)
    except OSError:
        shutil.copy(sfs, dst)
    return os.path.getsize(dst)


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
    for d in ("proc", "sys", "dev", "tmp", "run", "etc", "bin", "sbin", "mnt"):
        c.mkdir(d)
    # 1. asama (initramfs): busybox + kok sistemi bulmak icin suruculer
    c.file("usr/bin/busybox", open(os.path.join(stage, "usr/bin/busybox"), "rb").read(), 0o755)
    for a in BUSYBOX_APPLETS:
        c.symlink("usr/bin/" + a, "busybox")
    for a in ("findfs", "losetup", "modprobe"):
        c.symlink("sbin/" + a, "../usr/bin/busybox")
    c.symlink("lib", "usr/lib")
    c.tree(initrd_moduller(os.path.join(stage, "usr/lib/modules", kver), kver), "usr/lib/modules")
    c.file("init", open(os.path.join(ROOT, "lnx", "init"), "rb").read(), 0o755)
    # LumanovOS katmani: 1. asama bunu RAM'e kopyalayip Debian'in ustune koyar (/lumanov-katman -> /)
    K = "lumanov-katman/"
    L = K + "usr/lib/lumanov/"
    for d in ("dev", "proc", "sys", "run", "tmp", "mnt", "media", "veri"):
        c.mkdir(K + d)
    c.file(L + "busybox", open(os.path.join(stage, "usr/bin/busybox"), "rb").read(), 0o755)
    for f in ("init2", "oturum.sh", "udhcpc.sh", "wifi.sh", "wifi-olay.sh"):
        c.file(L + f, open(os.path.join(ROOT, "lnx", f), "rb").read(), 0o755)
    if extra and os.path.isdir(os.path.join(extra, "bin")):
        c.tree(os.path.join(extra, "bin"), L + "bin", skip=(L + "bin/sudo", L + "bin/firefox"))
    c.tree(os.path.join(ROOT, "rootfs", "usr/share/lumanov"), K + "usr/share/lumanov")    # dil dosyalari
    font = vga_font(pk)
    if font:
        c.file(K + "usr/share/lumanov/vgafont.bin", font)
    else:
        print("  UYARI: vgafont.bin uretilemedi")
    droid = os.path.join(ROOT, "rootfs", "usr/share/fonts/droid")
    if os.path.isdir(droid):                                   # CJK yedek yazi tipi (Brave, VSCodium)
        c.tree(droid, K + "usr/local/share/fonts/droid")
    ETC_ATLA = ("kullanicilar", "parolalar", "machine-id", "fonts", "ssl")
    etc = os.path.join(ROOT, "rootfs", "etc")
    for f in sorted(os.listdir(etc)):
        if f in ETC_ATLA:
            continue
        if os.path.isdir(os.path.join(etc, f)):
            c.tree(os.path.join(etc, f), K + "etc/" + f)
        else:
            c.file(K + "etc/" + f, open(os.path.join(etc, f), "rb").read(), 0o644)
    c.tree(os.path.join(ROOT, "rootfs", "home"), K + "home", uid=1000, gid=1000)
    # Terminal: LumanovOS komutlari (lsdev, ag, kablosuz, paylas...) Debian'inkilerden sonra aranir
    c.file(K + "etc/profile.d/lumanov.sh", b'case ":$PATH:" in *:/usr/lib/lumanov/bin:*) ;; *) PATH="$PATH:/usr/lib/lumanov/bin" ;; esac\n')
    data = c.finish()
    with open(os.path.join(OUT, "initrd.img"), "wb") as f:
        f.write(gzip.compress(data, 6))
    print("  LNX  build/lnx/vmlinuz (%s, %d MB) + initrd.img (%d MB)" % (
        kver, os.path.getsize(os.path.join(OUT, "vmlinuz")) >> 20, os.path.getsize(os.path.join(OUT, "initrd.img")) >> 20))
    if make_iso:
        lim = limine_files()
        kok = os.path.join(OUT, "iso-kok")
        import kokfs
        sfs = kokfs.kokfs(stage, kver, firmware_dir())
        n = iso_kok(kok, lim, sfs)
        sys.path.insert(0, os.path.join(ROOT, "lnx"))
        from iso import iso_yaz
        out = os.path.join(ROOT, "build", "LumanovOS-linux.iso")
        size = iso_yaz(out, kok, "boot/limine/limine-bios-cd.bin", "boot/limine/limine-uefi-cd.bin",
                       os.path.join(lim, "limine-bios-hdd.h"))
        print("  ISO  build/LumanovOS-linux.iso (%d MB, BIOS + UEFI, Debian kok sistemi %d MB)" % (size >> 20, n >> 20))


if __name__ == "__main__":
    main()
