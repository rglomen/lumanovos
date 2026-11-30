#!/bin/sh
# LumanovOS icin VirtualBox sanal makinesi olusturur ve ISO'dan baslatir (macOS / Linux).
#   ./virtualbox-kur.sh            -> "LumanovOS" adli VM, 8 GB disk
#   ./virtualbox-kur.sh Deneme 16  -> "Deneme" adli VM, 16 GB disk
# Acilista "LumanovOS Kurulum" sihirbazi gelir: Kur > disk sec > Sil ve Kur.
# Kurulumdan sonra ISO takili kalsa bile sistem diskten acilir.
set -e
cd "$(dirname "$0")"
VM=${1:-LumanovOS}
GB=${2:-8}
ISO="$(pwd)/$(ls LumanovOS-*.iso | head -n1)"
VBM=$(command -v VBoxManage || ls /Applications/VirtualBox.app/Contents/MacOS/VBoxManage 2>/dev/null | head -n1)
[ -n "$VBM" ] || { echo "VBoxManage bulunamadi: VirtualBox'i kurun (https://www.virtualbox.org)"; exit 1; }
[ -f "$ISO" ] || { echo "ISO bulunamadi (LumanovOS-*.iso bu klasorde olmali)"; exit 1; }
if "$VBM" showvminfo "$VM" >/dev/null 2>&1; then
    echo "'$VM' adli sanal makine zaten var. Baslatiliyor..."
    exec "$VBM" startvm "$VM"
fi
"$VBM" createvm --name "$VM" --ostype Other_64 --register
DIR=$("$VBM" showvminfo "$VM" --machinereadable | sed -n 's/^CfgFile="\(.*\)\/[^/]*"$/\1/p')
"$VBM" modifyvm "$VM" --memory 2048 --cpus 4 --ioapic on --firmware bios --rtcuseutc on \
    --graphicscontroller vboxvga --vram 32 \
    --nic1 nat --nictype1 82540EM \
    --usbxhci on --mouse usbtablet --keyboard ps2 \
    --boot1 dvd --boot2 disk --boot3 none --boot4 none
# ses (VirtualBox 7 ve eski surumlerde secenek adlari farkli)
"$VBM" modifyvm "$VM" --audio-driver default --audio-enabled on --audio-controller hda 2>/dev/null || \
"$VBM" modifyvm "$VM" --audiocontroller hda 2>/dev/null || true
"$VBM" createmedium disk --filename "$DIR/$VM.vdi" --size $((GB * 1024))
"$VBM" storagectl "$VM" --name SATA --add sata --controller IntelAhci --portcount 2
"$VBM" storageattach "$VM" --storagectl SATA --port 0 --device 0 --type hdd --medium "$DIR/$VM.vdi"
"$VBM" storageattach "$VM" --storagectl SATA --port 1 --device 0 --type dvddrive --medium "$ISO"
echo "Sanal makine hazir: $VM (2 GB RAM, 4 cekirdek, $GB GB disk). Baslatiliyor..."
"$VBM" startvm "$VM"
