#!/usr/bin/env python3
"""Firefox ESR, Wi-Fi araclari (wpa_supplicant, iw) ve Linux kutuphanelerini Alpine Linux'tan (v3.20, birkac dosya v3.21) indirip rootfs'e koyar.

Kullanim: python3 tools/linux-indir.py            (make linux ayni isi yapar)

Bu dosyalar (~270 MB, libxul.so tek basina 130 MB) GitHub'a konmaz. Hangi
dosyanin gerektigi ve SHA-256 ozeti tools/linux-dosyalari.txt'de yazilidir;
betik firefox-esr paketinin bagimlilik agacini cozer, paketleri indirir
(tools/.alpine-cache), listedeki her dosyayi cikarip ozetini dogrular.
Ozeti tutmayan dosya rootfs'e yazilmaz.
"""
import hashlib
import io
import os
import posixpath
import shutil
import sys
import tarfile
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MIRROR = "https://dl-cdn.alpinelinux.org/alpine/"
REPOS = ["main", "community"]
# dal -> (kok paketler, bagimliliklar da cozulsun mu)
BRANCHES = {
    "v3.20": (["firefox-esr", "xkeyboard-config", "musl", "wpa_supplicant", "iw", "wireless-regdb"], True),
    "v3.21": (["libx11", "libxau", "libxdmcp", "libbsd", "libmd", "libxcb"], False),
}
CACHE = os.path.join(ROOT, "tools", ".alpine-cache")
MANIFEST = os.path.join(ROOT, "tools", "linux-dosyalari.txt")
ROOTFS = os.path.join(ROOT, "rootfs")


def fetch(url):
    req = urllib.request.Request(url, headers={"User-Agent": "lumanovos-build"})
    with urllib.request.urlopen(req, timeout=120) as r:
        return r.read()


def load_index(branch):
    pkgs, provides = {}, {}
    for repo in REPOS:
        data = fetch("%s%s/%s/x86_64/APKINDEX.tar.gz" % (MIRROR, branch, repo))
        with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as t:
            text = t.extractfile("APKINDEX").read().decode()
        for block in text.split("\n\n"):
            f = {}
            for line in block.splitlines():
                if len(line) > 2 and line[1] == ":":
                    f[line[0]] = line[2:]
            if "P" not in f:
                continue
            p = {"name": f["P"], "ver": f["V"], "repo": repo, "branch": branch,
                 "deps": f.get("D", "").split(), "prov": f.get("p", "").split()}
            pkgs.setdefault(p["name"], p)
            for pv in p["prov"]:
                provides.setdefault(pv.split("=")[0], p["name"])
    return pkgs, provides


def closure(pkgs, provides, roots):
    todo, seen = list(roots), set()
    while todo:
        n = todo.pop()
        if n in seen:
            continue
        if n not in pkgs:
            n = provides.get(n)
            if not n or n in seen:
                continue
        seen.add(n)
        for d in pkgs[n]["deps"]:
            if d.startswith("!"):
                continue
            name = d.split(">")[0].split("<")[0].split("=")[0].split("~")[0]
            todo.append(name)
    return sorted(seen)


def extract(pkg, dest):
    fn = "%s-%s.apk" % (pkg["name"], pkg["ver"])
    path = os.path.join(CACHE, pkg["branch"] + "-" + fn)
    if not os.path.exists(path):
        print("  indir", pkg["branch"], fn)
        data = fetch("%s%s/%s/x86_64/%s" % (MIRROR, pkg["branch"], pkg["repo"], fn))
        with open(path + ".tmp", "wb") as f:
            f.write(data)
        os.replace(path + ".tmp", path)
    with tarfile.open(path, mode="r:gz", ignore_zeros=True) as t:
        for m in t.getmembers():
            if m.name.startswith(".") or m.name.startswith("/") or ".." in m.name.split("/"):
                continue                               # paket ustveri / guvensiz yol
            if m.isdir():
                os.makedirs(os.path.join(dest, m.name), exist_ok=True)
            elif m.isfile():
                out = os.path.join(dest, m.name)
                os.makedirs(os.path.dirname(out), exist_ok=True)
                with t.extractfile(m) as src, open(out, "wb") as dst:
                    shutil.copyfileobj(src, dst)
            elif m.issym():
                out = os.path.join(dest, m.name)
                os.makedirs(os.path.dirname(out), exist_ok=True)
                with open(out + ".~link", "w") as f:  # sembolik baglanti: hedefini not et
                    f.write(m.linkname)


def resolve(tree, rel, depth=0):
    """paket agacinda yolu bul; sembolik baglantilari izle"""
    p = os.path.join(tree, rel)
    if os.path.isfile(p):
        return p
    if os.path.isfile(p + ".~link") and depth < 16:
        target = open(p + ".~link").read()
        nrel = posixpath.normpath(posixpath.join(posixpath.dirname(rel), target)) if not target.startswith("/") else target.lstrip("/")
        return resolve(tree, nrel, depth + 1)
    # ust dizinlerden biri baglanti olabilir (or. /lib -> usr/lib)
    parts = rel.split("/")
    for i in range(len(parts) - 1, 0, -1):
        d = "/".join(parts[:i])
        if os.path.isfile(os.path.join(tree, d) + ".~link") and depth < 16:
            target = open(os.path.join(tree, d) + ".~link").read()
            nd = posixpath.normpath(posixpath.join(posixpath.dirname(d), target)) if not target.startswith("/") else target.lstrip("/")
            return resolve(tree, nd + "/" + "/".join(parts[i:]), depth + 1)
    return None


def main():
    want = []
    for line in open(MANIFEST):
        if line.startswith("#") or not line.strip():
            continue
        f = line.split()
        want.append((f[0], f[1], int(f[2]), f[3] if len(f) > 3 else "v3.20"))
    todo = []
    for rel, sha, size, br in want:
        p = os.path.join(ROOTFS, rel)
        if not (os.path.isfile(p) and os.path.getsize(p) == size and hashlib.sha256(open(p, "rb").read()).hexdigest() == sha):
            todo.append((rel, sha, size, br))
    if not todo:
        print("linux-indir: %d dosya zaten hazir" % len(want))
        return
    print("linux-indir: %d / %d dosya eksik, Alpine paketleri indiriliyor..." % (len(todo), len(want)))
    os.makedirs(CACHE, exist_ok=True)
    bad = 0
    for br in sorted({t[3] for t in todo}):
        roots, deps = BRANCHES[br]
        pkgs, provides = load_index(br)
        names = closure(pkgs, provides, roots) if deps else roots
        tree = os.path.join(CACHE, "agac-" + br)
        shutil.rmtree(tree, ignore_errors=True)
        os.makedirs(tree)
        for n in names:
            extract(pkgs[n], tree)
        for rel, sha, size, b in todo:
            if b != br:
                continue
            src = resolve(tree, rel)
            if not src:
                print("  EKSIK:", rel); bad += 1; continue
            data = open(src, "rb").read()
            if hashlib.sha256(data).hexdigest() != sha:
                print("  OZET TUTMUYOR:", rel); bad += 1; continue
            out = os.path.join(ROOTFS, rel)
            os.makedirs(os.path.dirname(out), exist_ok=True)
            with open(out, "wb") as f:
                f.write(data)
        shutil.rmtree(tree, ignore_errors=True)
    if bad:
        sys.exit("linux-indir: %d dosya alinamadi (Alpine aynasi degismis olabilir)" % bad)
    print("linux-indir: %d dosya rootfs'e yazildi ve dogrulandi" % len(todo))


if __name__ == "__main__":
    main()
