#!/usr/bin/sh
# Masaustu oturumu: pencere sunucusu ve uygulamalarin ortam degiskenleri
export PATH=/bin:/usr/bin:/sbin
export HOME=/root
export DISPLAY=:0
export LANG=tr_TR.UTF-8
[ -f /etc/locale.conf ] && . /etc/locale.conf && export LANG    # kurulumda secilen dil
export TERM=xterm-256color
export SSL_CERT_FILE=/etc/ssl/certs/ca-certificates.crt
export FONTCONFIG_FILE=/etc/fonts/fonts.conf FONTCONFIG_PATH=/etc/fonts
export GDK_BACKEND=x11 NO_AT_BRIDGE=1 MOZ_X11_EGL=0
export XDG_RUNTIME_DIR=/tmp XDG_CACHE_HOME=/tmp
export LD_LIBRARY_PATH=/usr/lib:/usr/lib/firefox-esr
exec /bin/windowserver
