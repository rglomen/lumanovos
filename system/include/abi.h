/* LumanovOS cekirdek <-> kullanici programlari arasindaki ortak sozlesme (ABI).
 * Hem kernel hem libc bu dosyayi kullanir. */
#pragma once
#include <stdint.h>

/* Sistem cagrisi: int 0x80, rax = numara, rdi/rsi/rdx/r10/r8 = argumanlar,
 * donus rax (negatif = -hata kodu) */
enum {
    SYS_EXIT = 0, SYS_WRITE, SYS_READ, SYS_OPEN, SYS_CLOSE,
    SYS_SPAWN, SYS_WAIT, SYS_GETPID, SYS_SLEEP, SYS_SBRK,
    SYS_READDIR, SYS_MKDIR, SYS_UNLINK, SYS_CLONE, SYS_RENAME,
    SYS_STAT, SYS_CHDIR, SYS_GETCWD, SYS_SYSINFO, SYS_PS,
    SYS_SEEK, SYS_CLEAR, SYS_REBOOT, SYS_KILL, SYS_TIME,
    SYS_FSINFO,
    /* masaustu */
    SYS_PIPE, SYS_WIN_CREATE, SYS_WIN_FLUSH, SYS_WIN_EVENT, SYS_WIN_CLOSE,
    SYS_WIN_TITLE, SYS_GUI_INFO, SYS_FONT, SYS_WM_CTL, SYS_NOTIFY,
    SYS_DEVLIST, SYS_NET, SYS_SOUND,
    SYS_SHM, SYS_PORT, SYS_FB, SYS_INPUT, SYS_SYSCTL, SYS_GETUID, SYS_SETUID, SYS_CHMOD, SYS_CHOWN, SYS_UPTIME,
    SYS_DUP2, SYS_SYNC, SYS_GETRANDOM, SYS_RADIO, SYS_USOCK, SYS_BLK,
    SYS_COUNT
};

#define O_RDONLY  0x000
#define O_WRONLY  0x001
#define O_RDWR    0x002
#define O_ACCMODE 0x003
#define O_CREAT   0x040
#define O_TRUNC   0x200
#define O_APPEND  0x400
#define O_NONBLOCK 0x800

#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

#define SPAWN_DETACH 1      /* arka plan: ebeveyn beklemez */

#define FT_FILE 1
#define FT_DIR  2

#define LUM_PATH_MAX 256
#define LUM_NAME_MAX 57

/* hata kodlari (Linux numaralariyla uyumlu) */
#define E_PERM         1
#define E_NOENT        2
#define E_SRCH         3
#define E_INTR         4
#define E_IO           5
#define E_NOEXEC       8
#define E_BADF         9
#define E_CHILD       10
#define E_AGAIN       11
#define E_NOMEM       12
#define E_FAULT       14
#define E_EXIST       17
#define E_NOTDIR      20
#define E_ISDIR       21
#define E_INVAL       22
#define E_NFILE       23
#define E_NOSPC       28
#define E_NAMETOOLONG 36
#define E_NOSYS       38
#define E_NOTEMPTY    39
#define E_PIPE        32
#define E_BUSY        16

struct lum_stat {
    uint32_t ino;
    uint32_t type;
    uint64_t size;
    uint64_t blocks;         /* dosyanin isaret ettigi veri bloklari */
    uint64_t shared_blocks;  /* bunlardan baska dosyalarla paylasilanlar (CoW) */
    uint64_t ctime;
    uint64_t mtime;
    uint32_t uid;            /* sahibi */
    uint32_t mode;           /* izinler: 0755 gibi (sahip rwx, digerleri rwx) */
};

struct lum_dirent {
    uint32_t ino;
    uint32_t type;
    uint64_t size;
    uint64_t mtime;
    char     name[64];
};

struct lum_sysinfo {
    uint64_t mem_total;      /* byte */
    uint64_t mem_free;
    uint64_t heap_total;
    uint64_t heap_used;
    uint64_t uptime_ms;
    uint64_t boot_time;      /* unix zamani */
    uint32_t tasks;
    uint32_t cpu_mhz;
    char     cpu_brand[48];
    char     cpu_vendor[16];
    uint64_t idle_ticks;     /* bosta gecen zamanlayici tikleri (CPU kullanimi icin) */
    uint64_t total_ticks;
    int64_t  tz_offset;      /* yerel saat farki (saniye) */
    uint32_t cpu_cores;      /* ACPI MADT mantiksal cekirdek sayisi */
    uint32_t cpu_online;     /* Aktif calisan SMP cekirdek sayisi */
    uint32_t lapic_ok;       /* Yerel APIC bulundu mu */
    uint32_t rdrand_ok;      /* Donanimsal RDRAND entropi kaynagi */
    uint32_t bat_present;    /* Dizustu bataryasi var mi (ACPI) */
    uint32_t bat_percent;    /* 0..100 */
    uint32_t bat_charging;   /* 1 = sarj oluyor / AC takili */
    uint32_t _pad_si;
    uint64_t core_idle_ticks[16];
    uint64_t core_total_ticks[16];
};

enum { PS_READY = 1, PS_RUNNING, PS_SLEEPING, PS_BLOCKED, PS_ZOMBIE };

struct lum_procinfo {
    int32_t  pid;
    int32_t  ppid;
    uint32_t state;
    uint32_t user;           /* 1 = kullanici modu sureci */
    int32_t  uid;
    uint64_t ticks;          /* kullandigi CPU tick */
    uint64_t mem_pages;      /* kullanici bellegi (4 KB sayfa) */
    char     name[32];
};

struct lum_fsinfo {
    uint64_t total_blocks;
    uint64_t free_blocks;
    uint64_t block_size;
    uint64_t total_inodes;
    uint64_t free_inodes;
    char     label[32];
    char     device[16];        /* orn. "ata0p2", "sata0p2", "ram0" */
    uint32_t live;              /* 1 = canli mod: RAM kopyasi, kalici degil */
    uint32_t pad;
};

/* SYS_NET islemleri. IP adresleri host sirasinda: a.b.c.d = a<<24|b<<16|c<<8|d */
enum { NET_INFO = 1, NET_DHCP, NET_PING, NET_RESOLVE, NET_NTP,
       NET_TCP_OPEN, NET_TCP_SEND, NET_TCP_RECV, NET_TCP_CLOSE,
       NET_TCP_LISTEN,      /* a = port -> dinleme soketi */
       NET_TCP_ACCEPT,      /* a = dinleme soketi, b = zaman asimi ms -> yeni soket / -E_AGAIN */
       NET_TCP_POLL };      /* a = soket -> okunabilir bayt sayisi, -E_IO: kapandi */
struct lum_netinfo {
    uint32_t present, link, configured, pad;
    uint8_t  mac[8];
    uint32_t ip, mask, gw, dns;
    uint64_t rx_packets, tx_packets, rx_bytes, tx_bytes;
    char     driver[24];
};

/* SYS_SOUND islemleri */
enum { SND_INFO = 1, SND_PLAY, SND_SET_VOLUME, SND_SET_MUTE, SND_PLAY_PCM, SND_STOP, SND_STATUS };
enum { SOUND_STARTUP = 0, SOUND_NOTIFY, SOUND_ERROR, SOUND_GLASS, SOUND_POP, SOUND_COUNT };
struct lum_soundinfo {
    uint32_t present, volume, muted, playing;
    char     device[40];
};
struct lum_pcm {
    uint64_t data;           /* kullanici PCM tampon adresi (int16 veya uint8) */
    uint32_t bytes;          /* toplam bayt uzunlugu */
    uint32_t rate;           /* ornekleme hizi (Hz: 8000..96000) */
    uint32_t channels;       /* 1 = mono, 2 = stereo */
    uint32_t bits;           /* 8 (isaretsiz) veya 16 (isaretli kucuk-endian) */
};

/* ---------------- IPC: paylasilan bellek + mesaj kapilari ---------------- */
enum { SHM_CREATE = 1, SHM_MAP, SHM_UNMAP, SHM_FREE, SHM_GRANT, SHM_MAP_LX };
enum { PORT_CREATE = 1, PORT_LOOKUP, PORT_SEND, PORT_RECV, PORT_DESTROY, PORT_WATCH };
#define MSG_MAX 512
struct lum_msg {
    int32_t sender;             /* gonderen pid (0 = kernel) */
    int32_t uid;                /* gonderenin kullanici kimligi */
    int32_t reply;              /* yanit kapisi */
    int32_t len;
    uint8_t data[MSG_MAX];
};
/* kernel mesajlari (sender == 0): data'nin ilk 4 bayti tur */
enum { KMSG_INPUT = 1, KMSG_PROC_EXIT, KMSG_NOTIFY };
#define KMSG_INJECT_REPLY (-0x4B4D)   /* Linux tabani: root sureclerin (VNC) enjekte ettigi kernel mesaji isareti (reply alani) */
enum { IN_KEY = 1, IN_MOUSE, IN_MOUSE_ABS };
struct lum_input {
    uint32_t kmsg;              /* KMSG_INPUT */
    uint32_t type;              /* IN_* */
    uint32_t key, ch, mods;
    int32_t  dx, dy, dz;        /* IN_MOUSE_ABS: dx,dy 0..32767 */
    uint32_t buttons;
};
struct lum_knotify { uint32_t kmsg; int32_t icon; char title[64]; char body[160]; };
struct lum_procexit { uint32_t kmsg; int32_t pid; int32_t code; };

/* ---------------- ekran aygiti (pencere sunucusu kullanir) ---------------- */
/* FB_MAP_RO (root): ekrani salt-okunur esler (VNC/ekran goruntusu); a = onceki eslemenin sayfa sayisi */
enum { FB_INFO = 1, FB_MAP, FB_SETMODE, FB_RELEASE, FB_MAP_RO };
#define FB_RO_BASE 0x0000600000000000ULL
struct lum_fbinfo {
    int32_t  width, height, pitch, bpp;     /* pitch: bayt */
    int32_t  can_switch;                    /* 1: calisirken degisir (BGA), 0: acilista */
    int32_t  nmodes;
    struct { int16_t w, h; } modes[24];
    char     driver[16];
};
/* INPUT_INJECT (root): a = struct lum_input * (uzak masaustu: VNC) */
enum { INPUT_CLAIM = 1, INPUT_RELEASE, INPUT_INJECT };
enum { SYSCTL_TZ = 1, SYSCTL_KBD_LAYOUT, SYSCTL_KBD_REPEAT, SYSCTL_VOLUME, SYSCTL_MUTE, SYSCTL_POWER };
#define SPAWN_AS_UID 0x100      /* spawn flags: uid = flags >> 16 (sadece root) */

/* SYS_USOCK: Unix soket bulusmasi (Linux istemcilerine hizmet veren yerel sunucular, or. X11)
 *   USOCK_LISTEN(ad) -> fd;  USOCK_ACCEPT(fd) -> fd / -E_AGAIN
 *   USOCK_READ(fd, buf, len) / USOCK_WRITE(fd, buf, len): bloklamaz (-E_AGAIN; okuma 0 = kapandi)
 *   USOCK_WAIT(ms): herhangi bir soket/boru hareketine kadar bekle */
enum { USOCK_LISTEN = 0, USOCK_ACCEPT, USOCK_READ, USOCK_WRITE, USOCK_WAIT };

/* SYS_RADIO: kablosuz ag kartlari + Bluetooth (op: 0 liste, 1 Bluetooth taramasi baslat) */
enum { RADIO_WIFI = 1, RADIO_BT_ADAPTER, RADIO_BT_DEVICE };
struct lum_radio {
    int  type;                  /* RADIO_* */
    int  rssi;                  /* BT aygiti: dBm (0 = bilinmiyor) */
    char name[48];
    char addr[24];              /* BT adresi / PCI konumu */
    char info[64];              /* surucu durumu, aygit sinifi ... */
};

/* SYS_BLK: ham disk erisimi (kurulum uygulamasi). Yalnizca root ya da canli modda;
 * bagli sistem bolumunun bulundugu diske yazilamaz. */
enum { BLK_OP_LIST = 0, BLK_OP_READ, BLK_OP_WRITE };
struct lum_blkinfo {
    char     name[16];          /* "sata0", "ata0p2", "ram0" */
    char     model[41];
    uint8_t  kind;              /* 1 ATA, 2 AHCI, 3 RAM, 4 bolum, 5 USB, 6 NVMe, 7 virtio */
    uint8_t  is_part, is_root;  /* bolum mu / bagli sistem bu aygitta mi */
    uint8_t  pad;
    uint64_t sectors;           /* 512 byte */
};
struct lum_blkio { int32_t dev; uint32_t n; uint64_t lba; void *buf; };   /* n <= 2048 */

/* SYS_DEVLIST: donanim listesi */
struct lum_devinfo {
    char bus[8];                /* "PCI", "USB", "Disk" */
    char kind[24];              /* "SATA denetleyici", "klavye", ... */
    char name[48];
    char driver[24];            /* "ahci", "xhci", "-" (surucu yok) */
};

/* ---------------- masaustu (GUI) ---------------- */
/* EV_RESIZE: x,y = yeni icerik boyutu; EV_SCROLL: y = tekerlek (+ asagi) */
enum { EV_NONE = 0, EV_KEY, EV_MOUSE_DOWN, EV_MOUSE_UP, EV_MOUSE_MOVE, EV_CLOSE, EV_RESIZE, EV_SCROLL, EV_THEME, EV_FOCUS, EV_MOVED };
/* EV_MOVED: x,y = icerigin ekrandaki yeni konumu (yalnizca ui_focus_events = true olanlara) */
/* EV_FOCUS: x = 1 odak geldi, 0 gitti (yalnizca ui_focus_events = true olan uygulamalara) */

/* EV_KEY: key = asagidakilerden biri, KEY_CHAR ise ch = Unicode kod noktasi */
enum {
    KEY_CHAR = 1, KEY_ENTER, KEY_BACKSPACE, KEY_TAB, KEY_ESC,
    KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_DELETE, KEY_HOME, KEY_END,
    KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6, KEY_F7, KEY_F8, KEY_F9, KEY_F10, KEY_F11, KEY_F12,
    KEY_PGUP, KEY_PGDN,
};
#define MOD_SHIFT 1
#define MOD_CTRL  2
#define MOD_ALT   4

struct gui_event {
    uint32_t type;
    uint32_t win;
    int32_t  x, y;          /* pencere icerigine gore */
    uint32_t key;
    uint32_t ch;
    uint32_t mods;
    uint32_t buttons;
};

#define WIN_CENTER    1
#define WIN_RESIZABLE 2
#define WIN_POPUP     4     /* cercevesiz, odak almaz, verilen ekran konumunda (acilir menu) */
#define WIN_ALPHA     8     /* piksel basina saydamlik (premultiplied ARGB) */

/* SYS_WM_CTL islemleri */
enum { WMCTL_WALLPAPER_GET = 1, WMCTL_WALLPAPER_SET, WMCTL_POWEROFF, WMCTL_LOCK, WMCTL_RELOAD, WMCTL_NOTIFY_TEST,
       WMCTL_LOGOUT,          /* oturumu kapat */
       WMCTL_USER_ADD,        /* str: "ad:tam ad:parola:yonetici(0/1)" (yonetici gerekir) */
       WMCTL_USER_DEL,        /* str: "ad" (yonetici gerekir) */
       WMCTL_USER_PASSWD,     /* str: "ad:eski:yeni" (kendisi ya da yonetici) */
       WMCTL_SET_TZ,          /* arg: dakika (yonetici) */
       WMCTL_SET_RES,         /* arg: w << 16 | h (yonetici) -> 0 hemen, 1 yeniden baslatinca */
       WMCTL_SESSION,         /* -> str: oturumdaki kullanici adi */
       WMCTL_HAS_PASSWORD,    /* str: ad -> 1 parolali, 0 parolasiz */
       WMCTL_SHARING,         /* ekran paylasimi (VNC). arg -1: sorgu; 0: kapat; 1: ac (str = parola, bos = eskisi)
                               * (yonetici) -> sonuc bit0 acik, bit1 parola var, bit2 calisiyor; str "ip:port" */
       WMCTL_ROOTOP,          /* yonetici islemi pencere sunucusunda (root): arg ROOTOP_* */
       WMCTL_USER_ADMIN,      /* str: ad, arg: 1 yonetici yap / 0 standart (yonetici) */
       WMCTL_USER_LOCK,       /* str: ad -> hesabi kilitle (yonetici; or. root'u devre disi birak) */
       WMCTL_USER_LOCKED,     /* str: ad -> 1 kilitli */
       WMCTL_AUTH,            /* str: "yonetici:parola" -> cagiran surece 5 dk yonetici yetkisi */
       WMCTL_IS_ADMIN,        /* -> 1: cagiran yonetici (ya da yetki verilmis) */
       WMCTL_SET_LANG };      /* str: dil kodu -> sistem geneli varsayilan dil (yonetici; giris ekrani) */
enum { ROOTOP_DHCP = 1, ROOTOP_NTP, ROOTOP_WIFI };   /* ROOTOP_WIFI: /etc/wifi.sh (yeni takilan kartlar) */
#define SHARE_ON      1
#define SHARE_HAS_PW  2
#define SHARE_RUNNING 4
#define WALLPAPER_COUNT 6
#define SETTINGS_PATH "/etc/ayarlar.conf"

struct win_req {
    int32_t  x, y, w, h;    /* icerik alani boyutu */
    uint32_t flags;
    char     title[48];
    /* kernel doldurur: */
    int32_t  id;
    int32_t  pitch;         /* piksel cinsinden satir uzunlugu (= ekran genisligi) */
    uint64_t buffer;        /* 0xAARRGGBB piksel tamponunun kullanici adresi */
};

struct gui_info {
    int32_t active;
    int32_t width, height;
    int32_t menubar_h, dock_h;
    int32_t bpp;
    char    driver[16];         /* "VESA VBE", "Bochs BGA" */
    int32_t dark;               /* koyu tema */
    uint32_t accent;            /* vurgu rengi */
    int32_t dbl_ms;             /* cift tiklama suresi */
    int32_t h24;
};
