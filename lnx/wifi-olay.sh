#!/usr/bin/sh
# wpa_cli olay betigi: $1 arayuz, $2 olay (CONNECTED / DISCONNECTED)
P=/run/udhcpc-$1.pid
case "$2" in
    CONNECTED)    [ -f $P ] && kill -USR1 "$(cat $P)" 2>/dev/null ;;   # yeni ag: adresi yenile
    DISCONNECTED) [ -f $P ] && kill -USR2 "$(cat $P)" 2>/dev/null ;;   # adresi birak
esac
