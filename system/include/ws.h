#pragma once
/* Pencere sunucusu protokolu: uygulamalar (libc/wsclient.c, libc/ui.c) ile
 * /bin/windowserver arasindaki mesajlar. Mesajlar kernel kapilariyla gider
 * (struct lum_msg, en fazla MSG_MAX bayt); piksel tamponlari paylasilan
 * bellektir: sunucu yaratir, uygulama esler. */
#include "abi.h"

#define WS_PORT "windowserver"

enum {
    /* uygulama -> sunucu */
    WS_CREATE = 1, WS_FLUSH, WS_TITLE, WS_CLOSE, WS_INFO, WS_CTL, WS_NOTIFY, WS_CLIP_SET, WS_CLIP_GET, WS_MOVE,
    /* sunucu -> uygulama */
    WS_CREATED = 100, WS_EVENT, WS_RESIZED, WS_INFO_R, WS_CTL_R, WS_CLIP_R,
};

#define WS_CLIP_MAX 480
struct ws_create  { uint32_t op; int32_t w, h; uint32_t flags; char title[48]; int32_t x, y; };   /* x,y: WIN_POPUP */
struct ws_move    { uint32_t op; int32_t win, x, y, w, h; };                  /* WIN_POPUP: konum/boyut */
struct ws_created { uint32_t op; int32_t win, shm, w, h, pitch; };          /* win < 0: hata */
struct ws_flush   { uint32_t op; int32_t win, x, y, w, h; };
struct ws_title   { uint32_t op; int32_t win; char title[96]; };
struct ws_close   { uint32_t op; int32_t win; };
struct ws_event   { uint32_t op; int32_t win; struct gui_event ev; };
struct ws_resized { uint32_t op; int32_t win, shm, w, h, pitch; };          /* yeni tampon */
struct ws_info_r  { uint32_t op; struct gui_info gi; };
struct ws_ctl     { uint32_t op; int32_t cmd; int64_t arg; char str[128]; };
struct ws_ctl_r   { uint32_t op; int32_t pad; int64_t result; char str[128]; };
struct ws_notify  { uint32_t op; int32_t icon; char title[64]; char body[160]; };
struct ws_clip    { uint32_t op; int32_t len; char text[WS_CLIP_MAX]; };
