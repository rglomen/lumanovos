#!/usr/bin/env python3
"""LumanovOS kok dosya sistemi (build/lnx/lumanov.sfs): Debian 13 + apt + Brave + VSCodium.

Paketler (lnx/debian.py, kilit dosyasi tools/debian-paketler.txt) bu bilgisayarda calistirilmaz:
Debian cekirdegiyle QEMU'da kisa omurlu bir derleme sanal makinesi acilir; o makine paketleri
dpkg ile kurar (lnx/kokfs-kur.sh), LumanovOS ayarlarini yapar (lnx/kokfs-ayar.sh) ve sonucu
squashfs olarak ikinci diske yazar. Girdiler degismedikce yeniden yapilmaz.
"""
import hashlib
import io
import os
import shutil
import subprocess
import sys
import tarfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import debian  # noqa: E402

ROOT = debian.ROOT
OUT = os.path.join(ROOT, "build", "lnx")
IS = os.path.join(OUT, "kokfs")
SFS = os.path.join(OUT, "lumanov.sfs")
QEMU = next((q for q in ("/opt/local/bin/qemu-system-x86_64", "/usr/local/bin/qemu-system-x86_64",
                         "/opt/homebrew/bin/qemu-system-x86_64") if os.path.exists(q)), "qemu-system-x86_64")
ACCEL = ["-accel", "hvf", "-accel", "tcg"] if sys.platform == "darwin" else ["-accel", "kvm", "-accel", "tcg"]

DPKG_CFG = b"""# LumanovOS: belgeler kurulmaz (lisans dosyalari kalir)
path-exclude /usr/share/doc/*
path-include /usr/share/doc/*/copyright
path-exclude /usr/share/man/*
path-exclude /usr/share/info/*
path-exclude /usr/share/lintian/*
"""

DERLEME_INIT = b"""#!/usr/bin/busybox sh
/usr/bin/busybox mkdir -p /bin /sbin /usr/sbin /proc /sys /dev /tmp /r
/usr/bin/busybox --install -s /bin
export PATH=/bin:/usr/bin:/sbin
mount -t proc proc /proc; mount -t sysfs sys /sys; mount -t devtmpfs dev /dev
mkdir -p /dev/pts; mount -t devpts devpts /dev/pts; mount -t tmpfs tmp /tmp
modprobe -a virtio_pci virtio_blk crc32c_generic ext4 squashfs loop 2>/dev/null
i=0; while [ ! -b /dev/vdc ] && [ $i -lt 50 ]; do sleep 0.1; i=$((i+1)); done
mke2fs -q -F /dev/vdc >/dev/null && mount -t ext4 /dev/vdc /r && mkdir -p /r/girdi && \\
    tar -x -f /dev/vda -C /r/girdi && sh /r/girdi/kur.sh /r && echo KOKFS-TAMAM || echo KOKFS-HATA
sync
poweroff -f
"""


def anahtar(paketler, anahtarlar, kver, firmware):
    h = hashlib.sha256()
    for p in paketler:
        h.update(p["sha256"].encode())
    for a in anahtarlar:
        h.update(a["sha256"].encode())
    for f in ("kokfs-kur.sh", "kokfs-ayar.sh", "kokfs.py"):
        h.update(open(os.path.join(ROOT, "lnx", f), "rb").read())
    h.update(kver.encode() + firmware.encode())
    return h.hexdigest()


def tar_dosya(t, ad, data, mode=0o644):
    ti = tarfile.TarInfo(ad)
    ti.size = len(data)
    ti.mode = mode
    ti.mtime = int(time.time())
    t.addfile(ti, io.BytesIO(data))


def girdi_yaz(yol, paketler, anahtarlar, moddir, kver, firmware):
    kok_filtre = lambda ti: (setattr(ti, "uid", 0), setattr(ti, "gid", 0), setattr(ti, "uname", "root"),
                             setattr(ti, "gname", "root"), ti)[-1]
    with tarfile.open(yol, "w", format=tarfile.GNU_FORMAT) as t:
        tar_dosya(t, "kur.sh", open(os.path.join(ROOT, "lnx", "kokfs-kur.sh"), "rb").read(), 0o755)
        tar_dosya(t, "ayar.sh", open(os.path.join(ROOT, "lnx", "kokfs-ayar.sh"), "rb").read(), 0o755)
        tar_dosya(t, "dpkg-lumanov.cfg", DPKG_CFG)
        temel = [p["dosya"] for p in paketler if p["temel"]]
        tar_dosya(t, "temel.txt", ("\n".join(temel) + "\n").encode())
        tar_dosya(t, "liste.txt", "".join("%s %s\n" % (p["ad"], p["dosya"]) for p in paketler).encode())
        for p in paketler:
            t.add(os.path.join(debian.DEBS, p["dosya"]), "deb/" + p["dosya"], filter=kok_filtre)
        for a in anahtarlar:
            t.add(os.path.join(debian.DEBS, a["ad"]), "katman/anahtar/" + a["ad"], filter=kok_filtre)
        # cekirdek modulleri ve donanim yazilimi: sonradan takilan aygitlar icin kok sistemde de olmali
        t.add(moddir, "katman/usr/lib/modules/" + kver, filter=kok_filtre)
        for d, dirs, fs in os.walk(firmware):
            dirs.sort()
            for f in sorted(fs):
                if f.startswith(".tamam"):
                    continue
                p = os.path.join(d, f)
                t.add(p, "katman/usr/lib/firmware/" + os.path.relpath(p, firmware), filter=kok_filtre)


def derleme_initrd(stage, kver):
    from hazirla import Cpio
    c = Cpio()
    c.file("usr/bin/busybox", open(os.path.join(stage, "usr/bin/busybox"), "rb").read(), 0o755)
    c.symlink("lib", "usr/lib")
    c.tree(os.path.join(stage, "usr/lib/modules"), "usr/lib/modules")
    c.file("init", DERLEME_INIT, 0o755)
    import gzip
    return gzip.compress(c.finish(), 1)


def sfs_boyutu(yol):
    with open(yol, "rb") as f:
        sb = f.read(96)
    if sb[:4] != b"hsqs":
        return 0
    return int.from_bytes(sb[40:48], "little")


def kokfs(stage, kver, firmware):
    paketler, anahtarlar = debian.indir()
    key = anahtar(paketler, anahtarlar, kver, firmware)
    if os.path.exists(SFS) and os.path.exists(SFS + ".anahtar") and open(SFS + ".anahtar").read() == key:
        return SFS
    print("  KOKFS Debian kok sistemi kuruluyor (%d paket, sanal makinede; birkac dakika)" % len(paketler))
    shutil.rmtree(IS, ignore_errors=True)
    os.makedirs(IS)
    girdi = os.path.join(IS, "girdi.tar")
    girdi_yaz(girdi, paketler, anahtarlar, os.path.join(stage, "usr/lib/modules", kver), kver, firmware)
    initrd = os.path.join(IS, "derleme-initrd.img")
    open(initrd, "wb").write(derleme_initrd(stage, kver))
    cikti = os.path.join(IS, "cikti.img")
    calisma = os.path.join(IS, "calisma.img")
    for yol, boy in ((cikti, 4 << 30), (calisma, 12 << 30)):
        with open(yol, "wb") as f:
            f.truncate(boy)
    cmd = [QEMU] + ACCEL + ["-smp", "4", "-m", "3072M", "-nographic", "-no-reboot",
                            "-kernel", os.path.join(stage, "boot", "vmlinuz-" + kver), "-initrd", initrd,
                            "-append", "console=ttyS0 loglevel=3 panic=-1",
                            "-drive", "file=%s,if=virtio,format=raw,readonly=on" % girdi,
                            "-drive", "file=%s,if=virtio,format=raw" % cikti,
                            "-drive", "file=%s,if=virtio,format=raw,cache=unsafe" % calisma,
                            "-nic", "none"]
    log = open(os.path.join(OUT, "kokfs.log"), "w")
    t0 = time.time()
    p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)
    ok = False
    son = []
    for raw in p.stdout:
        line = raw.decode("utf-8", "replace").rstrip("\r\n")
        log.write(line + "\n")
        son = (son + [line])[-40:]
        if line.startswith("KOKFS: "):
            print("    [%3ds] %s" % (time.time() - t0, line[7:]))
        if "KOKFS-TAMAM" in line:
            ok = True
    p.wait()
    log.close()
    if not ok:
        print("\n".join("    | " + l for l in son))
        raise SystemExit("kok dosya sistemi kurulamadi (ayrinti: build/lnx/kokfs.log)")
    boy = sfs_boyutu(cikti)
    if not boy:
        raise SystemExit("squashfs bulunamadi")
    boy = (boy + 4095) & ~4095
    with open(cikti, "rb") as s, open(SFS + ".tmp", "wb") as d:
        kalan = boy
        while kalan:
            b = s.read(min(kalan, 16 << 20))
            d.write(b)
            kalan -= len(b)
    os.replace(SFS + ".tmp", SFS)
    open(SFS + ".anahtar", "w").write(key)
    shutil.rmtree(IS, ignore_errors=True)
    print("  KOKFS build/lnx/lumanov.sfs (%d MB, %d sn)" % (boy >> 20, time.time() - t0))
    return SFS


if __name__ == "__main__":
    import hazirla
    pk = hazirla.packages()
    kpkg = pk["linux-image-amd64"]["Depends"].split(",")[0].split()[0]
    kver = kpkg[len("linux-image-"):]
    stage = os.path.join(OUT, "paket")
    if not os.path.exists(os.path.join(stage, ".tamam-" + kver)):
        raise SystemExit("once: make lnx")
    kokfs(stage, kver, hazirla.firmware_dir())
