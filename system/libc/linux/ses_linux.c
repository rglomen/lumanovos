/* =============================================================================
 *  LumanovOS libc - Linux ses arka ucu (ALSA, ioctl ile; alsa-lib gerekmez)
 *
 *  sound_call / sound_play_pcm / sound_stop / sound_status_ms: native cekirdekteki
 *  (Kernel/sound.c) davranisin aynisi:
 *    - sistem sesleri burada sentezlenir (48 kHz, 16 bit stereo)
 *    - calma arka planda ayri bir surecte (cift fork: zombi kalmaz)
 *    - ses seviyesi algisal egriyle (v^2) yazilimda; donanim mikseri acilista
 *      tam acik ve sessiz degil olarak ayarlanir (HDA kodekleri kapali baslar)
 *    - durum /run/lum-ses dosyasinda: "seviye sessiz pid bitis_ms"
 * ============================================================================= */
#include "lum.h"

#define RATE 48000

static inline long sys6(long n, long a, long b, long c, long d, long e, long f) {
    long r;
    register long r10 __asm__("r10") = d;
    register long r8 __asm__("r8") = e;
    register long r9 __asm__("r9") = f;
    __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9)
                     : "rcx", "r11", "memory");
    return r;
}
#define S1(n, a)       sys6(n, (long)(a), 0, 0, 0, 0, 0)
#define S2(n, a, b)    sys6(n, (long)(a), (long)(b), 0, 0, 0, 0)
#define S3(n, a, b, c) sys6(n, (long)(a), (long)(b), (long)(c), 0, 0, 0)
enum { L_open = 2, L_ioctl = 16, L_fork = 57, L_exit_group = 231, L_wait4 = 61, L_kill = 62, L_mmap = 9,
       L_setsid = 112, L_getpid = 39 };

/* ------------------------------------------------------------ durum */
struct ses_durum { int vol, mute, pid; uint64_t end; };

static void durum_oku(struct ses_durum *d) {
    d->vol = 70; d->mute = 0; d->pid = 0; d->end = 0;
    char b[96];
    int fd = open("/run/lum-ses", O_RDONLY);
    if (fd < 0) return;
    long n = read(fd, b, sizeof b - 1);
    close(fd);
    if (n <= 0) return;
    b[n] = 0;
    char *p = b;
    d->vol = (int)strtol(p, &p, 10);
    d->mute = (int)strtol(p, &p, 10);
    d->pid = (int)strtol(p, &p, 10);
    d->end = (uint64_t)strtol(p, &p, 10);
}

static void durum_yaz(const struct ses_durum *d) {
    int fd = (int)S3(L_open, "/run/lum-ses", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) return;
    dprintf(fd, "%d %d %d %lu\n", d->vol, d->mute, d->pid, (unsigned long)d->end);
    close(fd);
}

/* ------------------------------------------------------------ ALSA */
static int pcm_ac(char *name, size_t n) {
    char p[40];
    for (int card = 0; card < 4; card++)
        for (int dev = 0; dev < 4; dev++) {
            snprintf(p, sizeof p, "/dev/snd/pcmC%dD%dp", card, dev);
            int fd = (int)S3(L_open, p, O_RDWR, 0);
            if (fd >= 0) { if (name) snprintf(name, n, "%s", p); return fd; }
        }
    return -2;
}

static bool hw_params(int fd) {
    static uint8_t hp[608];
    memset(hp, 0, sizeof hp);
    for (int m = 0; m < 3; m++) memset(hp + 4 + m * 32, 0xFF, 32);          /* erisim, bicim, alt bicim */
    for (int k = 0; k < 12; k++) {                                         /* araliklar: [0, sonsuz] */
        uint32_t *iv = (uint32_t *)(hp + 260 + k * 12);
        iv[0] = 0; iv[1] = 0xFFFFFFFF; iv[2] = 0;
    }
    memset(hp + 4, 0, 32);       *(uint32_t *)(hp + 4) = 1u << 3;          /* RW_INTERLEAVED */
    memset(hp + 36, 0, 32);      *(uint32_t *)(hp + 36) = 1u << 2;         /* S16_LE */
    memset(hp + 68, 0, 32);      *(uint32_t *)(hp + 68) = 1u;              /* STD */
    #define IV(k, lo, hi) do { uint32_t *iv = (uint32_t *)(hp + 260 + (k) * 12); iv[0] = (lo); iv[1] = (hi); iv[2] = 4; } while (0)
    IV(0, 16, 16);              /* SAMPLE_BITS */
    IV(1, 32, 32);              /* FRAME_BITS */
    IV(2, 2, 2);                /* CHANNELS */
    IV(3, RATE, RATE);          /* RATE */
    IV(5, 512, 4096);           /* PERIOD_SIZE */
    IV(7, 2, 8);                /* PERIODS */
    #undef IV
    *(uint32_t *)(hp + 512) = 0xFFFFFFFF;                                  /* rmask */
    return S3(L_ioctl, fd, 0xC2604111 /* HW_PARAMS */, hp) == 0 && S3(L_ioctl, fd, 0x4140 /* PREPARE */, 0) == 0;
}

/* owner > 0: o surec (sesi baslatan uygulama) olurse calma durur */
static void pcm_yaz(int fd, const int16_t *s, uint32_t frames, int owner) {
    while (frames) {
        if (owner > 0 && S2(L_kill, owner, 0) == -3 /* ESRCH */) { S3(L_ioctl, fd, 0x4143 /* DROP */, 0); return; }
        uint32_t n = frames > 4096 ? 4096 : frames;
        struct { long result; const void *buf; unsigned long frames; } x = {0, s, n};
        long r = S3(L_ioctl, fd, 0x40184150 /* WRITEI_FRAMES */, &x);
        if (r == -32 /* EPIPE: tampon bosaldi */) { S3(L_ioctl, fd, 0x4140, 0); continue; }
        if (r < 0) return;
        s += x.result * 2;
        frames -= (uint32_t)x.result;
    }
    S3(L_ioctl, fd, 0x4144 /* DRAIN */, 0);
}

/* donanim mikseri: tum "Playback Volume" en yuksege, "Playback Switch" acik */
static void mikser_ac(void) {
    char p[32];
    for (int card = 0; card < 4; card++) {
        snprintf(p, sizeof p, "/dev/snd/controlC%d", card);
        int fd = (int)S3(L_open, p, O_RDWR, 0);
        if (fd < 0) continue;
        static uint8_t ids[64 * 128];
        struct { uint32_t offset, space, used, count; void *pids; uint8_t res[56]; } lst;
        memset(&lst, 0, sizeof lst);
        lst.space = 128; lst.pids = ids;
        if (S3(L_ioctl, fd, 0xC0505510 /* ELEM_LIST */, &lst) == 0) {
            for (uint32_t i = 0; i < lst.used; i++) {
                static uint8_t info[272];
                memset(info, 0, sizeof info);
                memcpy(info, ids + i * 64, 64);
                if (S3(L_ioctl, fd, 0xC1105511 /* ELEM_INFO */, info) < 0) continue;
                const char *name = (const char *)(info + 16);
                int type = *(int *)(info + 64);
                uint32_t count = *(uint32_t *)(info + 72);
                long max = *(long *)(info + 88);
                bool vol = strstr(name, "Playback Volume") && type == 2;
                bool sw = strstr(name, "Playback Switch") && type == 1;
                if (!vol && !sw) continue;
                static uint8_t val[1224];
                memset(val, 0, sizeof val);
                memcpy(val, ids + i * 64, 64);
                for (uint32_t k = 0; k < count && k < 128; k++) ((long *)(val + 72))[k] = vol ? max : 1;
                S3(L_ioctl, fd, 0xC4C85513 /* ELEM_WRITE */, val);
            }
        }
        close(fd);
    }
}

/* ------------------------------------------------------------ sentez */
static double sinx(double x) {                     /* x radyan */
    const double PI = 3.14159265358979323846;
    x -= (double)(long)(x / (2 * PI)) * 2 * PI;
    if (x > PI) x -= 2 * PI;
    if (x < -PI) x += 2 * PI;
    double x2 = x * x;                             /* Taylor, |x| <= pi */
    return x * (1 - x2 / 6 * (1 - x2 / 20 * (1 - x2 / 42 * (1 - x2 / 72 * (1 - x2 / 110 * (1 - x2 / 156))))));
}

struct voice { int freq, start, len, amp; };
#define MS(x) (RATE * (x) / 1000)

static uint32_t synth(int16_t *buf, const struct voice *v, int n, int total) {
    memset(buf, 0, (size_t)total * 4);
    for (int k = 0; k < n; k++) {
        int attack = RATE / 200;
        for (int i = 0; i < v[k].len && v[k].start + i < total; i++) {
            int env = i < attack ? 1000 * i / attack : 1000 - 1000 * (i - attack) / (v[k].len - attack);
            env = env * env / 1000;
            int s = (int)(sinx(2 * 3.14159265358979 * v[k].freq * i / RATE) * 32767) * env / 1000 * v[k].amp / 1000;
            int idx = (v[k].start + i) * 2;
            int l = buf[idx] + s;
            if (l > 32767) l = 32767;
            if (l < -32768) l = -32768;
            buf[idx] = buf[idx + 1] = (int16_t)l;
        }
    }
    return (uint32_t)total;
}

static uint32_t make(int16_t *buf, int id) {
    switch (id) {
    case SOUND_STARTUP: {
        static const struct voice v[] = {
            {523, 0, MS(1700), 300}, {659, MS(70), MS(1630), 260}, {784, MS(140), MS(1560), 240},
            {1047, MS(210), MS(1490), 200}, {262, 0, MS(1700), 220},
        };
        return synth(buf, v, 5, MS(1750));
    }
    case SOUND_NOTIFY: {
        static const struct voice v[] = {{1319, 0, MS(380), 330}, {988, MS(140), MS(520), 330}};
        return synth(buf, v, 2, MS(680));
    }
    case SOUND_ERROR: {
        static const struct voice v[] = {{220, 0, MS(260), 500}, {330, 0, MS(220), 250}, {440, 0, MS(160), 150}};
        return synth(buf, v, 3, MS(280));
    }
    case SOUND_GLASS: {
        static const struct voice v[] = {{1568, 0, MS(800), 380}, {3136, 0, MS(400), 120}, {2093, MS(30), MS(700), 150}};
        return synth(buf, v, 3, MS(850));
    }
    default: {
        static const struct voice v[] = {{740, 0, MS(90), 500}, {1480, 0, MS(60), 200}};
        return synth(buf, v, 2, MS(110));
    }
    }
}

/* ------------------------------------------------------------ calma */
static void stop_play(struct ses_durum *d) {
    if (d->pid > 0) S2(L_kill, d->pid, 9);
    d->pid = 0;
    d->end = 0;
}

/* frames (48 kHz stereo) arka planda cal; ms cinsinden sure doner */
static long play_bg(int16_t *pcm, uint32_t frames, int owner) {
    struct ses_durum d;
    durum_oku(&d);
    stop_play(&d);
    long ms = (long)((uint64_t)frames * 1000 / RATE);
    if (d.mute || d.vol <= 0) { durum_yaz(&d); return ms; }
    int g = d.vol * d.vol;                           /* algisal egri: 0..10000 */
    for (uint32_t i = 0; i < frames * 2; i++) pcm[i] = (int16_t)((int32_t)pcm[i] * g / 10000);
    int fds[2];
    pipe(fds, 0);
    long pid = S1(L_fork, 0);
    if (pid == 0) {
        S1(L_setsid, 0);
        long gp = S1(L_fork, 0);
        if (gp != 0) S1(L_exit_group, 0);            /* ara surec: torun init'e kalir */
        close(fds[0]);
        int me = (int)S1(L_getpid, 0);
        write(fds[1], &me, sizeof me);
        close(fds[1]);
        int fd = pcm_ac(0, 0);
        if (fd >= 0 && hw_params(fd)) pcm_yaz(fd, pcm, frames, owner);
        S1(L_exit_group, 0);
    }
    close(fds[1]);
    int gpid = 0;
    if (pid > 0) {
        int st;
        S3(L_wait4, pid, &st, 0);
        read(fds[0], &gpid, sizeof gpid);
    }
    close(fds[0]);
    d.pid = gpid;
    d.end = uptime_ms() + (uint64_t)ms;
    durum_yaz(&d);
    return ms;
}

static int16_t *sbuf;
static uint32_t sbuf_frames;
static bool ensure(uint32_t frames) {
    if (frames <= sbuf_frames) return true;
    free(sbuf);
    sbuf = malloc((size_t)frames * 4);
    sbuf_frames = sbuf ? frames : 0;
    return sbuf != 0;
}

long sound_call(long op, long a) {
    struct ses_durum d;
    switch (op) {
    case SND_INFO: {
        struct lum_soundinfo *s = (struct lum_soundinfo *)a;
        memset(s, 0, sizeof *s);
        durum_oku(&d);
        char name[40] = "";
        int fd = pcm_ac(name, sizeof name);
        if (fd >= 0) {
            close(fd);
            s->present = 1;
            char b[64];
            int f = open("/proc/asound/card0/id", O_RDONLY);
            long n = f >= 0 ? read(f, b, sizeof b - 1) : 0;
            if (f >= 0) close(f);
            if (n > 0) { b[n] = 0; char *nl = strchr(b, '\n'); if (nl) *nl = 0; snprintf(s->device, sizeof s->device, "ALSA: %s", b); }
            else snprintf(s->device, sizeof s->device, "ALSA");
        } else snprintf(s->device, sizeof s->device, "Ses aygiti yok");
        s->volume = (uint32_t)d.vol;
        s->muted = (uint32_t)d.mute;
        s->playing = d.end > uptime_ms();
        return 0;
    }
    case SND_PLAY:
        if (a < 0 || a >= SOUND_COUNT) return -22;
        if (!ensure(MS(1800))) return -12;
        { uint32_t n = make(sbuf, (int)a); play_bg(sbuf, n, 0); }
        return 0;
    case SND_SET_VOLUME:
        durum_oku(&d);
        d.vol = a < 0 ? 0 : a > 100 ? 100 : (int)a;
        durum_yaz(&d);
        if (getuid() == 0) mikser_ac();
        return 0;
    case SND_SET_MUTE:
        durum_oku(&d);
        d.mute = a != 0;
        if (d.mute) stop_play(&d);
        durum_yaz(&d);
        return 0;
    case SND_STOP:
        durum_oku(&d);
        stop_play(&d);
        durum_yaz(&d);
        return 0;
    case SND_STATUS: {
        durum_oku(&d);
        uint64_t now = uptime_ms();
        return d.end > now ? (long)(d.end - now) : 0;
    }
    }
    return -22;
}

int sound_play_pcm(const void *data, uint32_t bytes, uint32_t rate, int channels, int bits) {
    if (channels < 1 || channels > 2 || (bits != 8 && bits != 16) || rate < 4000 || rate > 96000 || !bytes) return -22;
    uint32_t fsz = (uint32_t)channels * (uint32_t)(bits / 8), in = bytes / fsz;
    if (!in) return 0;
    uint64_t out64 = (uint64_t)in * RATE / rate;
    if (out64 > (uint64_t)RATE * 600) out64 = (uint64_t)RATE * 600;     /* en fazla 10 dk */
    uint32_t out = (uint32_t)out64;
    if (!ensure(out)) return -12;
    const uint8_t *s8 = data;
    const int16_t *s16 = data;
    uint64_t step = ((uint64_t)rate << 16) / RATE, pos = 0;
    for (uint32_t i = 0; i < out; i++, pos += step) {
        uint32_t k = (uint32_t)(pos >> 16);
        if (k >= in) k = in - 1;
        int32_t l, r;
        if (bits == 16) { l = s16[k * (uint32_t)channels]; r = channels == 2 ? s16[k * 2 + 1] : l; }
        else { l = ((int32_t)s8[k * (uint32_t)channels] - 128) << 8; r = channels == 2 ? ((int32_t)s8[k * 2 + 1] - 128) << 8 : l; }
        sbuf[i * 2] = (int16_t)l;
        sbuf[i * 2 + 1] = (int16_t)r;
    }
    return (int)play_bg(sbuf, out, (int)S1(L_getpid, 0));     /* uygulama kapanir/coker ise ses de durur */
}

void sound_stop(void) { sound_call(SND_STOP, 0); }
long sound_status_ms(void) { return sound_call(SND_STATUS, 0); }
