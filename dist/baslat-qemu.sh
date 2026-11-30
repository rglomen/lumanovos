#!/bin/sh
# LumanovOS'u QEMU ile baslatir (Linux / macOS).
#   ./baslat-qemu.sh          normal (SATA/AHCI disk - Firefox icin hizli disk)
#   ./baslat-qemu.sh ide      eski IDE disk (DMA ile)
#   ./baslat-qemu.sh usb      USB bellekten acilis (klavye, fare, disk hepsi USB)
# Seri konsol bu terminale baglanir: kernel kayitlarini burada gorursun.
cd "$(dirname "$0")"
QEMU=$(command -v qemu-system-x86_64 || ls /opt/local/bin/qemu-system-x86_64 /opt/homebrew/bin/qemu-system-x86_64 /usr/local/bin/qemu-system-x86_64 2>/dev/null | head -n1)
if [ -z "$QEMU" ]; then
    echo "qemu-system-x86_64 bulunamadi."
    echo "  Ubuntu/Debian : sudo apt install qemu-system-x86"
    echo "  Fedora        : sudo dnf install qemu-system-x86"
    echo "  macOS         : brew install qemu   (ya da: sudo port install qemu)"
    exit 1
fi
IMG=lumanov.img
case "$1" in
    sata) DISK="-device ahci,id=sata -drive id=d0,file=$IMG,format=raw,if=none -device ide-hd,drive=d0,bus=sata.0" ;;
    usb)  DISK="-machine pc,i8042=off -device usb-kbd -drive id=u0,file=$IMG,format=raw,if=none -device usb-storage,drive=u0,bootindex=0" ;;
    ide)  DISK="-drive file=$IMG,format=raw,index=0,media=disk" ;;
    *)    DISK="-device ahci,id=sata -drive id=d0,file=$IMG,format=raw,if=none -device ide-hd,drive=d0,bus=sata.0" ;;
esac
ACCEL=""
AUDIO=coreaudio; [ "$(uname)" = Linux ] && AUDIO=pa
[ -r /dev/kvm ] && ACCEL="-accel kvm"
# macOS (Intel): Hypervisor.framework; yoksa QEMU yazilim emulasyonuna duser
[ "$(uname)" = Darwin ] && ACCEL="-accel hvf -accel tcg"
# qemu-xhci + usb-tablet: fare QEMU penceresine takilmaz
# Firefox icin 2 GB RAM ve 4 cekirdek
exec "$QEMU" $ACCEL -m 2048M -smp 4 -device qemu-xhci -device usb-tablet -nic user,model=e1000,hostfwd=tcp::5900-:5900 -audiodev $AUDIO,id=snd -device intel-hda -device hda-output,audiodev=snd $DISK -vga std -serial stdio -name LumanovOS
