#!/bin/bash
# LumanovOS ayarlari - derlenen Debian kok dosya sisteminin icinde (chroot) calisir.
set -e

echo lumanov > /etc/hostname
cat > /etc/hosts <<'E'
127.0.0.1	localhost
127.0.1.1	lumanov
::1		localhost ip6-localhost ip6-loopback
E

# diller: Turkce ve Ingilizce (uygulamalarin cevirileri ve tarih/sayi bicimleri)
sed -i 's/^# *\(tr_TR.UTF-8 UTF-8\)/\1/; s/^# *\(en_US.UTF-8 UTF-8\)/\1/' /etc/locale.gen
locale-gen
echo 'LANG=tr_TR.UTF-8' > /etc/default/locale
ln -sf /usr/share/zoneinfo/Europe/Istanbul /etc/localtime
echo Europe/Istanbul > /etc/timezone

# klavye: X11 uygulamalari icin Turkce Q
mkdir -p /etc/default
printf 'XKBMODEL="pc105"\nXKBLAYOUT="tr"\nXKBVARIANT=""\nXKBOPTIONS=""\n' > /etc/default/keyboard

# kullanicilar: root kilitli; lumanov yonetici (sudo), parolasiz canli oturum
getent group netdev >/dev/null || groupadd -r netdev
getent group render >/dev/null || groupadd -r render
getent group input >/dev/null || groupadd -r input
passwd -l root >/dev/null
useradd -u 1000 -U -M -d /home/lumanov -s /bin/bash -c Lumanov \
    -G sudo,audio,video,plugdev,netdev,render,input,users lumanov
passwd -d lumanov >/dev/null
# yeni kullanicilar (Ayarlar > Kullanicilar) ayni gruplara girer
sed -i 's/^#\?EXTRA_GROUPS=.*/EXTRA_GROUPS="audio video plugdev netdev render input users"/; s/^#\?ADD_EXTRA_GROUPS=.*/ADD_EXTRA_GROUPS=1/' /etc/adduser.conf

# apt: Debian + guvenlik guncellemeleri + Brave + VSCodium
rm -f /etc/apt/sources.list
cat > /etc/apt/sources.list.d/debian.sources <<'E'
Types: deb
URIs: https://deb.debian.org/debian
Suites: trixie trixie-updates
Components: main contrib non-free non-free-firmware
Signed-By: /usr/share/keyrings/debian-archive-keyring.gpg

Types: deb
URIs: https://deb.debian.org/debian-security
Suites: trixie-security
Components: main contrib non-free non-free-firmware
Signed-By: /usr/share/keyrings/debian-archive-keyring.gpg
E
install -m 644 /anahtar/brave-browser-archive-keyring.gpg /usr/share/keyrings/brave-browser-archive-keyring.gpg
install -m 644 /anahtar/vscodium-archive-keyring.asc /usr/share/keyrings/vscodium-archive-keyring.asc
rm -rf /anahtar
rm -f /etc/apt/sources.list.d/brave-browser-*.list /etc/apt/sources.list.d/vscodium.list
cat > /etc/apt/sources.list.d/brave-browser-release.sources <<'E'
Types: deb
URIs: https://brave-browser-apt-release.s3.brave.com
Suites: stable
Components: main
Architectures: amd64
Signed-By: /usr/share/keyrings/brave-browser-archive-keyring.gpg
E
cat > /etc/apt/sources.list.d/vscodium.sources <<'E'
Types: deb
URIs: https://download.vscodium.com/debs
Suites: vscodium
Components: main
Architectures: amd64
Signed-By: /usr/share/keyrings/vscodium-archive-keyring.asc
E

# Brave: yonetilen ayarlar (ilk acilista karsilama yok, Turkce)
mkdir -p /etc/brave/policies/managed
cat > /etc/brave/policies/managed/lumanov.json <<'E'
{
  "BraveStatsPingEnabled": false,
  "MetricsReportingEnabled": false,
  "DefaultBrowserSettingEnabled": false,
  "PromotionalTabsEnabled": false,
  "ApplicationLocaleValue": "tr"
}
E

# dbus: makine kimligi her acilista uretilir (kurulu sistemde kalicidir)
rm -f /etc/machine-id /var/lib/dbus/machine-id
: > /etc/machine-id

# cekirdek modulleri: kmod indeksleri (udev surucu yuklemesi)
for k in /usr/lib/modules/*; do depmod -a "${k##*/}"; done

# temel paketlerin elle acilan belgeleri (dpkg path-exclude onlara uygulanmadi)
find /usr/share/doc -type f ! -name copyright -delete 2>/dev/null || true
rm -rf /usr/share/man/* /usr/share/info/* /usr/share/lintian/*

apt-get clean
rm -rf /var/lib/apt/lists/* /var/cache/debconf/*-old /var/lib/dpkg/*-old /var/log/*.log /var/log/apt/*
rm -f /etc/ssh/ssh_host_* 2>/dev/null || true
