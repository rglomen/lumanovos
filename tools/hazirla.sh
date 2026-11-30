#!/bin/sh
# LumanovOS derleme araclarini tools/ altina indirir: Zig 0.13.0 (clang + lld) ve NASM.
# Sistemde zaten 'zig' (0.13.x) ve 'nasm' varsa Makefile onlari kullanir; bu betik gerekmez.
set -e
cd "$(dirname "$0")"
OS=$(uname -s); ARCH=$(uname -m)
case "$OS" in Darwin) ZOS=macos ;; Linux) ZOS=linux ;; *) echo "Desteklenmeyen sistem: $OS (Windows'ta WSL kullanin)"; exit 1 ;; esac
case "$ARCH" in x86_64|amd64) ZARCH=x86_64 ;; arm64|aarch64) ZARCH=aarch64 ;; *) echo "Desteklenmeyen islemci: $ARCH"; exit 1 ;; esac
dl() { if command -v curl >/dev/null; then curl -fL --progress-bar -o "$2" "$1"; else wget -O "$2" "$1"; fi; }

if [ -x zig/ziglang/zig ]; then
    echo "Zig zaten var: $(zig/ziglang/zig version)"
else
    Z=zig-$ZOS-$ZARCH-0.13.0
    echo "Zig 0.13.0 indiriliyor ($ZOS-$ZARCH)..."
    dl "https://ziglang.org/download/0.13.0/$Z.tar.xz" /tmp/$Z.tar.xz
    mkdir -p zig && tar -xJf /tmp/$Z.tar.xz -C zig && mv zig/$Z zig/ziglang && rm /tmp/$Z.tar.xz
    echo "Zig hazir: $(zig/ziglang/zig version)"
fi

if [ -x bin/nasm ] || command -v nasm >/dev/null; then
    echo "NASM zaten var"
elif [ "$OS" = Darwin ]; then
    echo "NASM indiriliyor..."
    dl https://www.nasm.us/pub/nasm/releasebuilds/2.16.03/macosx/nasm-2.16.03-macosx.zip /tmp/nasm.zip
    mkdir -p bin && unzip -o -j -q /tmp/nasm.zip 'nasm-2.16.03/nasm' -d bin && rm /tmp/nasm.zip
    chmod +x bin/nasm
else
    echo "NASM yok. Kurun:  sudo apt install nasm   (Fedora: sudo dnf install nasm, Arch: sudo pacman -S nasm)"
fi
echo
echo "Ayrica gerekenler: python3, make, QEMU (calistirmak icin)."
echo "Sonraki adim:  make linux  (Firefox, istege bagli)  ->  make  ->  make run"
