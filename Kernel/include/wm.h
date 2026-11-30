#pragma once
/* Ekran + girdi aygitlari. Masaustu artik kernelde degil: /bin/windowserver
 * (kullanici sureci) ekran tamponunu esler, girdiyi kendi kapisina alir.
 * Bu katman kernelin geri kalanina eski wm_* adlariyla hizmet verir. */
#include <stdbool.h>
#include <stdint.h>
#include "abi.h"

void    display_init(const uint8_t *bios_font);
bool    wm_available(void);                 /* grafik kart var mi */
bool    wm_active(void);                    /* bir pencere sunucusu girdiyi aldi mi */
void    wm_mouse_event(int dx, int dy, int buttons, int wheel);   /* kesme baglami */
void    wm_mouse_abs(int x, int y, int buttons, int wheel);       /* x,y: 0..32767 */
void    wm_key_event(uint32_t key, uint32_t ch, uint32_t mods);
const uint8_t *wm_font(void);
void    wm_task_exit(int pid);
void    wm_notify(const char *title, const char *body, int icon);   /* sunucuya kernel bildirimi */
void    wm_app_crashed(const char *name, const char *reason);
int64_t fb_syscall(uint64_t op, uint64_t a, uint64_t b);
int64_t input_syscall(uint64_t op, uint64_t a);
