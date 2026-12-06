/* LumanovOS kullanici kutuphanesi (libc) - tum programlar bunu kullanir */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdbool.h>
#include "abi.h"

/* LumanovOS programlarinin dizini. Linux tabaninda /bin Debian'indir (cat, ls ayni adlar). */
#ifdef LUM_LINUX
#define LUM_BIN "/usr/lib/lumanov/bin/"
#define LUM_LIB "/usr/lib/lumanov/"
#else
#define LUM_BIN "/bin/"
#define LUM_LIB "/etc/"
#endif

long tz_offset(void);               /* yerel saat farki (Ayarlar > Tarih ve Saat) */
#define TZ_OFFSET tz_offset()

/* ---- sistem cagrilari ---- */
__attribute__((noreturn)) void exit(int code);
long     write(int fd, const void *buf, size_t len);
long     read(int fd, void *buf, size_t len);
int      open(const char *path, int flags);
int      close(int fd);
int      dup2(int oldfd, int newfd);
void     sync(void);
long     seek(int fd, long off, int whence);
int      spawn(const char *path, char *const argv[], int flags);
int      wait(int pid);
int      getpid(void);
void     sleep_ms(uint64_t ms);
void    *sbrk(long incr);
int      readdir(const char *path, int index, struct lum_dirent *ent);
int      mkdir(const char *path);
int      unlink(const char *path);
int      clone(const char *src, const char *dst);   /* CoW kopya */
int      rename(const char *src, const char *dst);
int      stat(const char *path, struct lum_stat *st);
int      chdir(const char *path);
int      getcwd(char *buf, size_t len);
int      sysinfo(struct lum_sysinfo *si);
int      ps(struct lum_procinfo *buf, int max);
void     clear_screen(void);
int      reboot(void);                       /* yalnizca root; kullanicilar wm_ctl(WMCTL_POWEROFF, 1) */
int      kill(int pid);
uint64_t time(void);
int      fsinfo(struct lum_fsinfo *fi);
int      spawn_io(const char *path, char *const argv[], int flags, const int fds[3]);
int      pipe(int fds[2], int flags);              /* flags: O_NONBLOCK okuma ucu icin */
int      gui_info(struct gui_info *gi);              /* pencere sunucusuna sorar */
int      get_font(void *buf4096);
long     wm_ctl(long op, long arg);                 /* pencere sunucusu komutu (WMCTL_*) */
long     wm_ctl_str(long op, long arg, const char *str, char *out, int outlen);
/* ---- IPC ve aygitlar */
long     shm_create(uint64_t size);
void    *shm_map(long id);
void    *shm_map_linux_sz(long shmid, unsigned long *size);   /* Linux System V bolgesi (MIT-SHM) */
int      shm_unmap(void *addr);
int      shm_free(long id);
int      shm_grant(long id, int pid);              /* pid'in eslemesine izin ver */
int      port_create(const char *name);            /* name = 0: adsiz (yanit kapisi) */
int      port_lookup(const char *name);
int      port_send(int port, struct lum_msg *m);   /* m->len, m->reply doldurulmali */
int      port_recv(int port, struct lum_msg *m, long timeout_ms);  /* 0 = zaman asimi */
int      port_destroy(int port);
int      port_watch(int port);                     /* surec olumlerini bildir (root) */
int      fb_info(struct lum_fbinfo *i);
void    *fb_map(void);
int      fb_setmode(int w, int h);
int      fb_release(void);
void     fb_damage(int x, int y, int w, int h);   /* cizilen alani ekran kartina bildir (Linux DRM) */
int      input_claim(int port);
const void *fb_map_ro(long old_pages);              /* root: ekrani salt-okunur esle */
int      input_inject(const struct lum_input *e);   /* root: uzak masaustu girdisi */
int      sysctl(int op, long v);
uint64_t uptime_ms(void);
/* ---- kullanicilar */
int      getuid(void);
int      geteuid(void);
char   **lx_environ(void);                                                   /* Linux: ortam degiskenleri */
int      lx_setenv(const char *kv);                                          /* "AD=deger" */
void    *lx_fbdev_map(int *w, int *h, int *pitch, int *bpp, uint64_t *ident, uint64_t *size);  /* /dev/fb0 */
void     lx_fbdev_unmap(void *p, uint64_t size);
uint64_t lx_fbdev_ident(void);
void     lx_console_graphics(int on);                                        /* metin konsolunu gizle */
int      lx_execve(const char *path, char *const argv[], char *const envp[]);   /* Linux: sureci degistir */
int      lx_set_ids(int uid, int gid, int ngroups, const int *groups);          /* root: kimlik + gruplar */
int      lx_echo(int fd, int on);                                               /* uc birim yankisi */
int      lx_pty_spawn(const char *path, char *const argv[], int cols, int rows, int *master);  /* sahte uc birimde (PTY) baslat */
int      lx_pty_resize(int master, int cols, int rows);                         /* TIOCSWINSZ: SIGWINCH gider */
int      setuid(int uid);
int      chmod(const char *path, int mode);
int      chown(const char *path, int uid);
struct user { char name[32]; int uid; char home[64]; char full[48]; int admin; int gid; char shell[32]; };
/* Linux tabani: /etc/passwd + /etc/group + /etc/shadow (yonetici = sudo grubu); yerli: /etc/kullanicilar */
int      user_list(struct user *out, int max);     /* giris yapabilen kullanicilar (uid >= 1000) */
int      user_by_uid(int uid, struct user *u);
int      user_by_name(const char *name, struct user *u);
const char *home_dir(void);                        /* oturumdaki kullanicinin ev dizini */
int      user_check_password(const char *name, const char *pw);   /* root: 1 dogru */
int      user_set_password(const char *name, const char *pw);     /* root */
int      user_locked(const char *name);                           /* 1: hesap kilitli (parolayla girilemez) */
int      user_lock(const char *name);                             /* root: hesabi kilitle */
int      user_hash_password(const char *pw, char *hash, size_t n); /* Linux: $6$ ozeti (yeni tuzla) */
int      user_create(const char *name, const char *full, const char *pw, int admin);  /* root -> uid */
int      user_remove(const char *name);                           /* root (ev dizinine dokunmaz) */
int      user_set_admin(const char *name, int admin);             /* root: sudo grubu */
bool     user_in_group(const char *name, const char *group);
int      user_groups(const char *name, int primary, int *gids, int max);
int      lx_chown_gid(const char *path, int uid, int gid);        /* uid/gid birlikte (-1: degistirme) */
void     sha256(const void *data, size_t len, uint8_t out[32]);

/* ---- dil (ceviri) sistemi: system/libc/dil.c, docs/DIL.md
 *  _("Türkçe metin")  -> etkin dildeki karsiligi (yoksa metnin kendisi)
 *  N_("...")          -> yalnizca isaret (dizi ilklendiricileri); kullanirken _(dizi[i]) */
struct dil_bilgi { char kod[16]; char ad[48]; };
const char *dil_cevir(const char *s);
int         dil_yukle(const char *kod);          /* "tr", "en", ... ; 0 = tamam */
const char *dil_kodu(void);                      /* etkin dil */
void        dil_tercih(char *out, size_t n);     /* ayarlardan secilen dil kodu */
int         dil_listesi(struct dil_bilgi *out, int max);   /* kurulu diller (ilki Turkce) */
#define _(s)  dil_cevir(s)
#define N_(s) (s)
int      devlist(struct lum_devinfo *d, int max);
int      blk_list(struct lum_blkinfo *b, int max);     /* ham diskler (kurulum) */
int      blk_io(int write, struct lum_blkio *io);    /* 0 = tamam */
int      radio_list(struct lum_radio *r, int max);   /* kablosuz kartlar + Bluetooth */
int      radio_scan(void);
/* Wi-Fi (Linux tabani: wpa_supplicant uzerinden; yerli: -E_NOSYS) */
enum { WIFI_ACIK, WIFI_WEP, WIFI_WPA, WIFI_WPA3, WIFI_KURUMSAL };                 /* guvenlik */
enum { WIFI_BAGLI_DEGIL, WIFI_TARANIYOR, WIFI_BAGLANIYOR, WIFI_BAGLI, WIFI_KAPALI };  /* durum */
struct lum_wifi_ag { char ssid[33]; char bssid[18]; int sinyal; int frekans; int guvenlik; int bagli; int kayitli; };
struct lum_wifi_durum { int durum; char arayuz[32]; char ssid[33]; char ip[20]; };
int      wifi_arayuz(char *out, int n);                       /* ilk kablosuz arayuz; yoksa -E_NOENT */
int      wifi_durum(struct lum_wifi_durum *d);
int      wifi_tara(void);                                     /* sonuclar birkac saniyede gelir */
int      wifi_liste(struct lum_wifi_ag *out, int max);         /* bagli olan once, sinyale gore */
int      wifi_baglan(const char *ssid, const char *parola);    /* parola: acik/kayitli agda NULL */
int      wifi_kes(void);
int      wifi_unut(const char *ssid);
/* Unix soket sunucusu (Linux istemcileri icin; or. X11) */
int      usock_listen(const char *name);            /* "/yol" ya da "@soyut" */
int      usock_accept(int fd);                      /* -E_AGAIN: bekleyen yok */
long     usock_read(int fd, void *buf, long len);   /* bloklamaz; 0 = karsi taraf kapatti */
long     usock_write(int fd, const void *buf, long len);
void     usock_wait(long ms);                          /* Bluetooth taramasi (~12 s) */
/* ag */
int      net_info(struct lum_netinfo *n);
int      net_dhcp(void);
long     net_ping(uint32_t ip, long timeout_ms);       /* gidis-donus ms ya da hata */
int      net_resolve(const char *name, uint32_t *ip);  /* DNS ya da "1.2.3.4" */
long     net_ntp(void);                                /* saati internetten esitle */
int      tcp_open(uint32_t ip, int port);
long     tcp_send(int s, const void *buf, long n);
long     tcp_recv(int s, void *buf, long n);           /* 0 = baglanti kapandi */
int      tcp_close(int s);
int      tcp_listen(int port);                        /* sunucu soketi */
int      tcp_accept(int s, long timeout_ms);          /* yeni baglanti ya da -E_AGAIN */
long     tcp_poll(int s);                             /* okunabilir bayt, <0: kapandi */
void     ip_to_str(uint32_t ip, char *out);
/* ses */
long     sound_call(long op, long arg);
#define  sound_play(id)     sound_call(SND_PLAY, id)
#define  sound_volume(v)    sound_call(SND_SET_VOLUME, v)
#define  sound_mute(m)      sound_call(SND_SET_MUTE, m)
#define  sound_info(i)      sound_call(SND_INFO, (long)(i))
int      sound_play_pcm(const void *data, uint32_t bytes, uint32_t rate, int channels, int bits);
void     sound_stop(void);
long     sound_status_ms(void);
int      getrandom(void *buf, size_t len);
int      notify(const char *title, const char *body, int icon);   /* masaustu bildirimi (icon: ICON_*) */
int      clip_set(const char *text, int len);      /* sistem panosuna kopyala */
int      clip_get(char *out, int maxlen);          /* sistem panosundan oku */

/* ---- string ---- */
void  *memset(void *d, int c, size_t n);
void  *memcpy(void *d, const void *s, size_t n);
void  *memmove(void *d, const void *s, size_t n);
int    memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
int    strcmp(const char *a, const char *b);
int    strncmp(const char *a, const char *b, size_t n);
char  *strcpy(char *d, const char *s);
char  *strcat(char *d, const char *s);
char  *strchr(const char *s, int c);
char  *strrchr(const char *s, int c);
char  *strdup(const char *s);
int    atoi(const char *s);
long   atol(const char *s);
long   strtol(const char *s, char **end, int base);
char  *strstr(const char *h, const char *n);
void  *memchr(const void *s, int c, size_t n);

/* ---- stdio ---- */
int  printf(const char *fmt, ...);
int  vprintf(const char *fmt, va_list ap);
int  snprintf(char *buf, size_t size, const char *fmt, ...);
int  vsnprintf(char *buf, size_t size, const char *fmt, va_list ap);
int  dprintf(int fd, const char *fmt, ...);
int  puts(const char *s);
int  putchar(int c);
int  getchar(void);
int  readline(char *buf, int max);   /* yankili, backspace ve UTF-8 destekli */
const char *strerror(int err);       /* -hata veya +hata */

/* ---- bellek ---- */
void *malloc(size_t n);
void *calloc(size_t n, size_t size);
void *realloc(void *p, size_t n);
void  free(void *p);

/* ---- zaman ---- */
struct tm_lite { int year, mon, day, hour, min, sec, wday; };
void time_to_tm(uint64_t t, struct tm_lite *tm);
void format_size(uint64_t bytes, char *out, size_t size);   /* 1.5 MB gibi */
