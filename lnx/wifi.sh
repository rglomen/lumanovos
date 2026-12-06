#!/bin/sh
# Kablosuz aglar: her kablosuz arayuz icin wpa_supplicant + DHCP.
# init acilista ve gec takilan kartlar icin (USB) cagirir; pencere sunucusu da
# Ayarlar > Ag acilinca cagirir (ROOTOP_WIFI). Kayitli aglar wpa_supplicant.conf'ta
# (kurulu sistemde /etc kalici oldugu icin yeniden baslatmada otomatik baglanir).
CONF=/etc/wpa_supplicant/wpa_supplicant.conf
[ -x /usr/sbin/wpa_supplicant ] || exit 0
if [ ! -f $CONF ]; then
    mkdir -p /etc/wpa_supplicant
    printf 'ctrl_interface=DIR=/run/wpa_supplicant GROUP=netdev\nupdate_config=1\np2p_disabled=1\n' > $CONF
    chmod 600 $CONF
fi
chmod 600 $CONF                                  # kayitli Wi-Fi parolalari: yalnizca root
mkdir -p /run/wpa_supplicant
umask 077                                        # wpa_supplicant SAVE_CONFIG'de dosyayi yeniden yazar
for d in /sys/class/net/*; do
    n=${d##*/}
    [ -d "$d/wireless" ] || [ -e "$d/phy80211" ] || continue
    [ -S "/run/wpa_supplicant/$n" ] && continue
    ip link set "$n" up 2>/dev/null
    /usr/sbin/wpa_supplicant -B -i "$n" -c $CONF -D nl80211,wext -P "/run/wpa-$n.pid" >/dev/null 2>&1 || continue
    # baglanti kurulunca DHCP'yi yenile (wpa_cli olay betigi)
    /usr/sbin/wpa_cli -B -i "$n" -p /run/wpa_supplicant -a /usr/lib/lumanov/wifi-olay.sh >/dev/null 2>&1
    [ -f "/run/udhcpc-$n.pid" ] || /usr/lib/lumanov/busybox udhcpc -b -i "$n" -s /usr/lib/lumanov/udhcpc.sh -p "/run/udhcpc-$n.pid" >/dev/null 2>&1
done
