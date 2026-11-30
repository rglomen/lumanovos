/* Ses cekirdegi: sistem seslerinin sentezi, ses seviyesi, oynatma zamanlayicisi.
 * Kernelde kayan nokta yok: sinus gfx_isin() tablosundan dogrusal aradegerle,
 * zarflar tamsayi ile hesaplanir. */
#include "sound.h"
#include "abi.h"
#include "drivers.h"
#include "gfx.h"
#include "lib.h"
#include "mm.h"
#include "task.h"

#define RATE     48000
#define MAX_SEC  12
#define DEF_BYTES (RATE * 4 * MAX_SEC)

static struct snd_drv *drv;
static int16_t *buf;
static uint32_t buf_bytes;
static int volume = 70;
static bool muted;
static uint64_t stop_at;
static int snd_chan;

void snd_register(struct snd_drv *d) { if (!drv) drv = d; }

/* sin(derece/1000) * 32767, dogrusal aradeger */
static int sine(uint32_t mdeg) {
    uint32_t d = mdeg / 1000 % 360, f = mdeg % 1000;
    int a = gfx_isin((int)d), b = gfx_isin((int)(d + 1) % 360);
    return (a + (b - a) * (int)f / 1000) * 32767 / 1000;
}

struct voice { int freq, start, len, amp; };    /* start/len: ornek, amp: 0..1000 */

static uint32_t synth(const struct voice *v, int n, int total) {
    memset(buf, 0, (size_t)total * 4);
    for (int k = 0; k < n; k++) {
        uint32_t ph = 0, inc = (uint32_t)v[k].freq * 15 / 2;     /* milidere / ornek */
        int attack = RATE / 200;                                 /* 5 ms */
        for (int i = 0; i < v[k].len && v[k].start + i < total; i++) {
            int env = i < attack ? 1000 * i / attack : 1000 - 1000 * (i - attack) / (v[k].len - attack);
            env = env * env / 1000;                                   /* yumusak sonum */
            int s = sine(ph) * env / 1000 * v[k].amp / 1000;
            ph += inc;
            int idx = (v[k].start + i) * 2;
            int l = buf[idx] + s;
            if (l > 32767) l = 32767;
            if (l < -32768) l = -32768;
            buf[idx] = buf[idx + 1] = (int16_t)l;
        }
    }
    return (uint32_t)total * 4;
}

#define MS(x) (RATE * (x) / 1000)

static uint32_t make(int id) {
    switch (id) {
    case SOUND_STARTUP: {
        static const struct voice v[] = {
            {523, 0, MS(1700), 300}, {659, MS(70), MS(1630), 260}, {784, MS(140), MS(1560), 240},
            {1047, MS(210), MS(1490), 200}, {262, 0, MS(1700), 220},
        };
        return synth(v, 5, MS(1750));
    }
    case SOUND_NOTIFY: {
        static const struct voice v[] = {{1319, 0, MS(380), 330}, {988, MS(140), MS(520), 330}};
        return synth(v, 2, MS(680));
    }
    case SOUND_ERROR: {
        static const struct voice v[] = {{220, 0, MS(260), 500}, {330, 0, MS(220), 250}, {440, 0, MS(160), 150}};
        return synth(v, 3, MS(280));
    }
    case SOUND_GLASS: {
        static const struct voice v[] = {{1568, 0, MS(800), 380}, {3136, 0, MS(400), 120}, {2093, MS(30), MS(700), 150}};
        return synth(v, 3, MS(850));
    }
    default: {
        static const struct voice v[] = {{740, 0, MS(90), 500}, {1480, 0, MS(60), 200}};
        return synth(v, 2, MS(110));
    }
    }
}

static void start_dma_bytes(uint32_t bytes) {
    int g = volume * volume;                                     /* algisal egri: 0..10000 */
    for (uint32_t i = 0; i < bytes / 2; i++) buf[i] = (int16_t)((int32_t)buf[i] * g / 10000);
    /* tampon donguyle calinabilir: sonuna sessizlik birak */
    uint32_t padded = (bytes + RATE / 10 * 4 + 255u) & ~255u;
    if (padded > buf_bytes) padded = buf_bytes & ~255u;
    if (bytes > padded) bytes = padded;
    if (padded > bytes) memset((uint8_t *)buf + bytes, 0, padded - bytes);
    if (drv->start(buf, padded) == 0) {
        stop_at = pit_ticks() + (uint64_t)bytes / 4 * pit_hz() / RATE + (drv->cyclic ? 4 : 2);
        task_wakeup(&snd_chan);
    }
}

void sound_play(int id) {
    if (!drv || !buf || muted || volume <= 0) return;
    drv->stop();
    stop_at = 0;
    uint32_t bytes = make(id);
    start_dma_bytes(bytes);
}

static int64_t sound_play_user_pcm(const struct lum_pcm *req) {
    if (!drv || !buf) return -E_NOSYS;
    if (req->channels < 1 || req->channels > 2) return -E_INVAL;
    if (req->bits != 8 && req->bits != 16) return -E_INVAL;
    if (req->rate < 4000 || req->rate > 96000 || !req->bytes) return -E_INVAL;
    if (req->data < USER_BASE || req->data > USER_END || req->bytes > USER_END - req->data) return -E_FAULT;

    uint32_t frame_sz = req->channels * (req->bits / 8);
    uint32_t in_frames = req->bytes / frame_sz;
    if (!in_frames) return 0;

    uint64_t out_frames64 = (uint64_t)in_frames * RATE / req->rate;
    uint32_t max_frames = (buf_bytes - (RATE / 10 * 4)) / 4;
    uint32_t out_frames = out_frames64 > max_frames ? max_frames : (uint32_t)out_frames64;
    if (!out_frames) return 0;

    drv->stop();
    stop_at = 0;
    if (muted || volume <= 0) {
        return (int64_t)((uint64_t)out_frames * 1000 / RATE);
    }

    const uint8_t *src8 = (const uint8_t *)req->data;
    const int16_t *src16 = (const int16_t *)req->data;
    uint64_t step_fp = ((uint64_t)req->rate << 16) / RATE;
    uint64_t pos_fp = 0;

    for (uint32_t i = 0; i < out_frames; i++) {
        uint32_t idx = (uint32_t)(pos_fp >> 16);
        uint32_t frac = (uint32_t)(pos_fp & 0xFFFFu);
        if (idx >= in_frames) idx = in_frames - 1;
        uint32_t idx2 = idx + 1 < in_frames ? idx + 1 : idx;

        int32_t l0, r0, l1, r1;
        if (req->bits == 16) {
            if (req->channels == 2) {
                l0 = src16[idx * 2];     r0 = src16[idx * 2 + 1];
                l1 = src16[idx2 * 2];    r1 = src16[idx2 * 2 + 1];
            } else {
                l0 = r0 = src16[idx];
                l1 = r1 = src16[idx2];
            }
        } else {
            if (req->channels == 2) {
                l0 = ((int32_t)src8[idx * 2] - 128) << 8;     r0 = ((int32_t)src8[idx * 2 + 1] - 128) << 8;
                l1 = ((int32_t)src8[idx2 * 2] - 128) << 8;    r1 = ((int32_t)src8[idx2 * 2 + 1] - 128) << 8;
            } else {
                l0 = r0 = ((int32_t)src8[idx] - 128) << 8;
                l1 = r1 = ((int32_t)src8[idx2] - 128) << 8;
            }
        }
        buf[i * 2]     = (int16_t)(l0 + (((l1 - l0) * (int32_t)frac) >> 16));
        buf[i * 2 + 1] = (int16_t)(r0 + (((r1 - r0) * (int32_t)frac) >> 16));
        pos_fp += step_fp;
    }

    start_dma_bytes(out_frames * 4);
    return (int64_t)((uint64_t)out_frames * 1000 / RATE);
}

void sound_set_volume(int v) { volume = v < 0 ? 0 : v > 100 ? 100 : v; }
void sound_set_mute(bool m) { muted = m; if (m && drv) { drv->stop(); stop_at = 0; } }

static int snd_main(void *arg) {
    (void)arg;
    for (;;) {
        if (stop_at && pit_ticks() >= stop_at) { if (drv->cyclic) drv->stop(); stop_at = 0; }
        uint64_t now = pit_ticks();
        task_block_timeout(&snd_chan, stop_at ? (stop_at > now ? (stop_at - now) * 1000 / pit_hz() + 1 : 1) : 5000);
    }
    return 0;
}

void sound_start(void) {
    if (!drv) return;
    buf_bytes = DEF_BYTES;
    buf = pmm_alloc_pages(buf_bytes / PAGE_SIZE + 1);
    if (!buf) {
        buf_bytes = RATE * 4 * 2;
        buf = pmm_alloc_pages(buf_bytes / PAGE_SIZE + 1);
    }
    if (!buf) { drv = 0; return; }
    task_create_kernel("ses", snd_main, 0);
}

int64_t sound_syscall(uint64_t op, uint64_t a) {
    switch (op) {
    case SND_INFO: {
        if (a < USER_BASE || a + sizeof(struct lum_soundinfo) > USER_END) return -E_FAULT;
        struct lum_soundinfo *s = (void *)a;
        memset(s, 0, sizeof *s);
        s->present = drv != 0;
        s->volume = (uint32_t)volume;
        s->muted = muted;
        s->playing = (stop_at && pit_ticks() < stop_at) ? 1u : 0u;
        strlcpy(s->device, drv ? drv->name : "Ses aygiti yok", sizeof s->device);
        return 0;
    }
    case SND_PLAY:       if (a >= SOUND_COUNT) return -E_INVAL; sound_play((int)a); return drv ? 0 : -E_NOSYS;
    case SND_SET_VOLUME: sound_set_volume((int)a); return 0;
    case SND_SET_MUTE:   sound_set_mute(a != 0); return 0;
    case SND_PLAY_PCM: {
        if (a < USER_BASE || a + sizeof(struct lum_pcm) > USER_END) return -E_FAULT;
        return sound_play_user_pcm((const struct lum_pcm *)a);
    }
    case SND_STOP:
        if (drv) drv->stop();
        stop_at = 0;
        return 0;
    case SND_STATUS: {
        uint64_t now = pit_ticks();
        return (stop_at && stop_at > now) ? (int64_t)((stop_at - now) * 1000 / pit_hz()) : 0;
    }
    }
    return -E_INVAL;
}
