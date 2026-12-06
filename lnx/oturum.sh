#!/bin/sh
# Masaustu oturumu: pencere sunucusu ve uygulamalarin ortam degiskenleri
export PATH=/usr/local/bin:/usr/bin:/bin:/usr/local/sbin:/usr/sbin:/sbin:/usr/lib/lumanov/bin
export HOME=/root
export DISPLAY=:0
export LANG=tr_TR.UTF-8
[ -f /etc/default/locale ] && . /etc/default/locale && export LANG
[ -f /etc/locale.conf ] && . /etc/locale.conf && export LANG    # kurulumda secilen dil
export TERM=xterm-256color
export XDG_DATA_DIRS=/usr/local/share:/usr/share XDG_CONFIG_DIRS=/etc/xdg
export GDK_BACKEND=x11 NO_AT_BRIDGE=1
exec /usr/lib/lumanov/bin/windowserver
