/* Lumanov Video & Muzik Oynatici (/bin/videolar)
 *  - MP4 (ISO BMFF MJPEG + PCM ses), RIFF AVI (MJPEG / DIB + ses), LMV1 ve WAV PCM oynatir
 *  - Donanim ses senkronizasyonu (HDA / AC'97 PCM), canli spektrum ekolayzeri,
 *    etkilesimli zaman cizelgesi, Oynat/Duraklat (Bosluk), 0.5x / 1x / 2x hiz, Tekrar kipi */
#include "ui.h"
#include "codec.h"

#define TOP_H  40
#define BOT_H  68
#define MAX_V  48

static window_t *win;
static video_t vid;
static audio_t wav;
static bool is_audio_only;
static uint64_t media_bytes;
static char cur_dir[LUM_PATH_MAX], files[MAX_V][64];
static int nfiles, cur_idx;
static bool playing = true, looping = true, scrubbing = false;
static int speed_idx = 1;       /* 0 = 0.5x, 1 = 1x, 2 = 2x */
static const int speed_num[3] = {1, 1, 2};
static const int speed_den[3] = {2, 1, 1};
static const char *speed_lbl[3] = {"0.5x", "1x", "2x"};
static char err_msg[96];

static rect_t btn_prev(void)  { return rect_make(10, 6, 32, 28); }
static rect_t btn_next(void)  { return rect_make(46, 6, 32, 28); }
static rect_t bar_scrub(void) { return rect_make(16, win->h - BOT_H + 10, win->w - 32, 14); }
static rect_t btn_play(void)  { return rect_make(16, win->h - 36, 92, 28); }
static rect_t btn_rew(void)   { return rect_make(114, win->h - 36, 78, 28); }
static rect_t btn_loop(void)  { return rect_make(win->w - 168, win->h - 36, 84, 28); }
static rect_t btn_spd(void)   { return rect_make(win->w - 76, win->h - 36, 60, 28); }

static bool has_ext_ci(const char *s, const char *ext) {
    size_t l = strlen(s), el = strlen(ext);
    if (l <= el) return false;
    for (size_t i = 0; i < el; i++) {
        char c = s[l - el + i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if (c != ext[i]) return false;
    }
    return true;
}

static bool is_media(const char *s) {
    return has_ext_ci(s, ".mp4") || has_ext_ci(s, ".lmv") || has_ext_ci(s, ".avi") || has_ext_ci(s, ".wav");
}

static void sync_audio_from_frame(void) {
    sound_stop();
    if (!playing || scrubbing) return;
    const uint8_t *pcm = 0;
    uint32_t total_b = 0, rate = 0;
    int ch = 0, bits = 0;

    if (is_audio_only && wav.pcm) {
        pcm = wav.pcm; total_b = wav.bytes; rate = wav.rate; ch = wav.channels; bits = wav.bits;
    } else if (vid.audio_pcm && vid.audio_bytes > 0) {
        pcm = vid.audio_pcm; total_b = vid.audio_bytes;
        rate = vid.audio_rate; ch = vid.audio_channels; bits = vid.audio_bits;
    }
    if (!pcm || !rate || !ch || !bits) return;

    int cur_f = vid.cur_frame > 0 ? vid.cur_frame - 1 : 0;
    int fps = vid.fps > 0 ? vid.fps : 24;
    uint32_t frame_sz = (uint32_t)(ch * (bits / 8));
    uint64_t sample_off = (uint64_t)cur_f * rate / (uint32_t)fps;
    uint64_t byte_off = sample_off * frame_sz;
    if (byte_off >= total_b) return;
    uint32_t play_rate = rate * (uint32_t)speed_num[speed_idx] / (uint32_t)speed_den[speed_idx];
    sound_play_pcm(pcm + byte_off, (uint32_t)(total_b - byte_off), play_rate, ch, bits);
}

static void render_audio_visualizer(int frame_idx) {
    if (!is_audio_only || !vid.canvas || !wav.pcm) return;
    int w = vid.width, h = vid.height;
    for (int y = 0; y < h; y++) {
        uint32_t row_col = gfx_mix(RGB(14, 18, 34), RGB(26, 16, 44), y * 255 / h);
        for (int x = 0; x < w; x++) vid.canvas[y * w + x] = row_col;
    }

    uint32_t frame_sz = (uint32_t)(wav.channels * (wav.bits / 8));
    uint32_t total_samples = wav.bytes / frame_sz;
    uint32_t center_s = (uint32_t)((uint64_t)frame_idx * wav.rate / (uint32_t)vid.fps);
    if (center_s >= total_samples) center_s = total_samples > 0 ? total_samples - 1 : 0;

    /* 20 bantli gercek PCM genlik spektrumu + ust dalga formu */
    int nbars = 20;
    int bw = (w - 32) / nbars;
    uint32_t win_s = wav.rate / 24;
    if (win_s < 64) win_s = 64;

    for (int b = 0; b < nbars; b++) {
        uint32_t stride = (uint32_t)(b + 1);
        int64_t energy = 0;
        int cnt = 0;
        for (uint32_t k = 0; k < 48; k++) {
            uint32_t si = center_s + k * stride;
            if (si >= total_samples) break;
            int s = 0;
            if (wav.bits == 16) s = ((const int16_t *)wav.pcm)[si * (uint32_t)wav.channels];
            else s = ((int)wav.pcm[si * (uint32_t)wav.channels] - 128) << 8;
            int prev = 0;
            if (si >= stride) {
                if (wav.bits == 16) prev = ((const int16_t *)wav.pcm)[(si - stride) * (uint32_t)wav.channels];
                else prev = ((int)wav.pcm[(si - stride) * (uint32_t)wav.channels] - 128) << 8;
            }
            int d = s - prev;
            if (d < 0) d = -d;
            energy += d;
            cnt++;
        }
        int avg = cnt > 0 ? (int)(energy / cnt) : 0;
        int bh = avg * (h - 48) / 22000;
        if (bh < 6) bh = 6;
        if (bh > h - 36) bh = h - 36;
        int x0 = 16 + b * bw;
        uint32_t ctop = RGB(70 + b * 8, 220 - b * 5, 255);
        uint32_t cbot = RGB(95, 85, 235);
        for (int yy = h - 16 - bh; yy < h - 16; yy++) {
            uint32_t col = gfx_mix(ctop, cbot, (yy - (h - 16 - bh)) * 255 / (bh > 0 ? bh : 1));
            for (int xx = x0 + 2; xx < x0 + bw - 2; xx++)
                vid.canvas[yy * w + xx] = col;
        }
    }

    /* Ust dalga cizgisi */
    int mid_y = 34;
    for (int x = 16; x < w - 16; x++) {
        uint32_t si = center_s + (uint32_t)(x - 16) * 4;
        if (si >= total_samples) break;
        int s = wav.bits == 16 ? ((const int16_t *)wav.pcm)[si * (uint32_t)wav.channels]
                               : (((int)wav.pcm[si * (uint32_t)wav.channels] - 128) << 8);
        int wy = mid_y - s * 22 / 32768;
        if (wy >= 4 && wy < h - 4) {
            vid.canvas[wy * w + x] = RGB(140, 240, 255);
            if (wy + 1 < h) vid.canvas[(wy + 1) * w + x] = RGB(70, 150, 220);
        }
    }
}

static void close_media(void) {
    sound_stop();
    codec_video_close(&vid);
    codec_audio_close(&wav);
    is_audio_only = false;
}

static void open_current(void) {
    err_msg[0] = '\0';
    close_media();
    if (nfiles <= 0) {
        snprintf(err_msg, sizeof err_msg, _("Bu klasörde medya (.mp4, .avi, .lmv, .wav) bulunamadı."));
        return;
    }
    char full[LUM_PATH_MAX];
    snprintf(full, sizeof full, "%s/%s", strcmp(cur_dir, "/") ? cur_dir : "", files[cur_idx]);

    if (has_ext_ci(files[cur_idx], ".wav")) {
        if (!codec_load_wav(full, &wav, &media_bytes)) {
            snprintf(err_msg, sizeof err_msg, _("Ses dosyası açılamadı: %s"), files[cur_idx]);
            return;
        }
        is_audio_only = true;
        vid.width = 320;
        vid.height = 180;
        vid.fps = 24;
        vid.total_frames = (wav.duration_ms * 24 + 999) / 1000;
        if (vid.total_frames < 1) vid.total_frames = 1;
        vid.cur_frame = 1;
        vid.canvas = calloc((size_t)vid.width * vid.height, 4);
        vid.codec_name = _("WAV PCM Ses");
        render_audio_visualizer(0);
    } else {
        if (!codec_video_open_file(&vid, full, &media_bytes)) {
            snprintf(err_msg, sizeof err_msg, _("Video açılamadı: %s"), files[cur_idx]);
            return;
        }
        codec_video_next_frame(&vid);
    }

    playing = true;
    sync_audio_from_frame();
    char title[64];
    snprintf(title, sizeof title, _("%s — Videolar"), files[cur_idx]);
    ui_title(win, title);
}

static void scan_dir(const char *dir, const char *pick) {
    snprintf(cur_dir, sizeof cur_dir, "%s", dir);
    nfiles = 0; cur_idx = 0;
    struct lum_dirent e;
    for (int i = 0; nfiles < MAX_V && readdir(cur_dir, i, &e) > 0; i++) {
        if (e.type == FT_FILE && is_media(e.name)) {
            if (pick && !strcmp(e.name, pick)) cur_idx = nfiles;
            snprintf(files[nfiles++], sizeof files[0], "%s", e.name);
        }
    }
    open_current();
}

static void fmt_time(int frames, int fps, char *out, size_t n) {
    if (fps <= 0) fps = 24;
    int tenths = frames * 10 / fps;
    int sec = tenths / 10, min = sec / 60;
    snprintf(out, n, "%02d:%02d.%d", min, sec % 60, tenths % 10);
}

static void seek_to_frame(int target) {
    if (!vid.canvas || vid.total_frames <= 0) return;
    if (target < 0) target = 0;
    if (target >= vid.total_frames) target = vid.total_frames - 1;
    if (is_audio_only) {
        vid.cur_frame = target + 1;
        render_audio_visualizer(target);
    } else {
        codec_video_seek(&vid, target);
    }
}

static void seek_to_x(int x) {
    if (!vid.canvas || vid.total_frames <= 0) return;
    rect_t sb = bar_scrub();
    int rel = x - sb.x;
    if (rel < 0) rel = 0;
    if (rel > sb.w) rel = sb.w;
    int target = (int)((int64_t)rel * (vid.total_frames - 1) / (sb.w > 0 ? sb.w : 1));
    seek_to_frame(target);
}

static void draw(void) {
    canvas_t *c = &win->c;
    int W = win->w, H = win->h;
    gfx_fill(c, 0, 0, W, H, RGB(14, 14, 18));

    gfx_fill(c, 0, 0, W, TOP_H, RGB(26, 26, 32));
    gfx_fill(c, 0, TOP_H - 1, W, 1, RGB(50, 50, 58));
    ui_button(c, btn_prev(), "<", false);
    ui_button(c, btn_next(), ">", false);
    if (nfiles > 0) {
        char info[140], sz[16];
        format_size(media_bytes, sz, sizeof sz);
        if (is_audio_only && wav.pcm) {
            snprintf(info, sizeof info, _("%s  (%d/%d)   •   %s (%u Hz, %d-bit %s)   •   %s"),
                     files[cur_idx], cur_idx + 1, nfiles, vid.codec_name, wav.rate, wav.bits,
                     wav.channels == 2 ? _("Stereo") : _("Mono"), sz);
        } else if (vid.canvas) {
            snprintf(info, sizeof info, _("%s  (%d/%d)   •   %s%s   •   %d×%d @ %d FPS (%s)"),
                     files[cur_idx], cur_idx + 1, nfiles, vid.codec_name,
                     vid.audio_pcm ? _(" + Ses") : "", vid.width, vid.height, vid.fps, sz);
        } else {
            snprintf(info, sizeof info, "%s", files[cur_idx]);
        }
        ui_text_clip(c, 88, 12, W - 100, info, RGB(230, 230, 238));
    }

    rect_t stage = rect_make(0, TOP_H, W, H - TOP_H - BOT_H);
    if (!vid.canvas) {
        ui_text_center(c, stage, err_msg[0] ? err_msg : _("Medya yok"), RGB(150, 150, 160));
    } else {
        int mw = stage.w - 20, mh = stage.h - 16;
        if (mw < 16) mw = 16;
        if (mh < 16) mh = 16;
        int dw, dh;
        if (vid.width * mh > vid.height * mw) { dw = mw; dh = vid.height * mw / vid.width; }
        else { dh = mh; dw = vid.width * mh / vid.height; }
        int dx = stage.x + (stage.w - dw) / 2;
        int dy = stage.y + (stage.h - dh) / 2;
        codec_blit_bilinear(c->px, c->pitch, stage.x, stage.y, stage.x + stage.w, stage.y + stage.h,
                            dx, dy, dw, dh, vid.canvas, vid.width, vid.height);
        gfx_frame(c, dx - 1, dy - 1, dw + 2, dh + 2, RGB(54, 54, 62));
    }

    int by = H - BOT_H;
    gfx_fill(c, 0, by, W, BOT_H, RGB(26, 26, 32));
    gfx_fill(c, 0, by, W, 1, RGB(50, 50, 58));

    rect_t sb = bar_scrub();
    gfx_round(c, sb.x, sb.y + 4, sb.w, 6, 3, RGB(64, 64, 74));
    int shown_f = vid.cur_frame > 0 ? vid.cur_frame - 1 : 0;
    if (vid.total_frames > 1) {
        int fill_w = (int)((int64_t)sb.w * shown_f / (vid.total_frames - 1));
        if (fill_w > 0) gfx_round(c, sb.x, sb.y + 4, fill_w, 6, 3, UI_ACCENT);
        gfx_circle(c, sb.x + fill_w, sb.y + 7, 6, RGB(255, 255, 255));
        gfx_circle(c, sb.x + fill_w, sb.y + 7, 3, UI_ACCENT);
    }

    ui_button(c, btn_play(), playing ? _("Duraklat") : _("Oynat"), playing);
    ui_button(c, btn_rew(), _("Başa Sar"), false);
    ui_button(c, btn_loop(), looping ? _("Tekrar: Açık") : _("Tekrar: Kapalı"), looping);
    ui_button(c, btn_spd(), speed_lbl[speed_idx], false);

    if (vid.canvas) {
        char t1[16], t2[16], tc[80];
        fmt_time(shown_f, vid.fps, t1, sizeof t1);
        fmt_time(vid.total_frames, vid.fps, t2, sizeof t2);
        snprintf(tc, sizeof tc, _("%s / %s   (Kare %d / %d)"), t1, t2, shown_f + 1, vid.total_frames);
        ui_text_clip(c, 206, H - 30, W - 386, tc, RGB(200, 200, 210));
    }
    ui_flush(win);
}

int main(int argc, char **argv) {
    win = ui_open_ex(_("Videolar"), 760, 490, WIN_RESIZABLE);
    if (!win) return 1;
    if (argc > 1) {
        struct lum_stat st;
        if (stat(argv[1], &st) == 0 && st.type == FT_DIR) {
            scan_dir(argv[1], 0);
        } else {
            char d[LUM_PATH_MAX];
            snprintf(d, sizeof d, "%s", argv[1]);
            char *s = strrchr(d, '/');
            if (s) {
                const char *nm = s + 1;
                if (s == d) d[1] = '\0'; else *s = '\0';
                scan_dir(d, nm);
            } else {
                char cwd[LUM_PATH_MAX];
                getcwd(cwd, sizeof cwd);
                scan_dir(cwd, argv[1]);
            }
        }
    } else {
        char def[96];
        snprintf(def, sizeof def, "%s/Videolar", home_dir());
        scan_dir(def, 0);
    }

    uint64_t next_frame_ms = uptime_ms();
    for (;;) {
        draw();
        long wait_ms = -1;
        if (playing && vid.canvas && !scrubbing) {
            int interval = 1000 * speed_den[speed_idx] / ((vid.fps > 0 ? vid.fps : 24) * speed_num[speed_idx]);
            if (interval < 12) interval = 12;
            uint64_t now = uptime_ms();
            if (now >= next_frame_ms) {
                bool advanced = false;
                if (is_audio_only) {
                    if (vid.cur_frame < vid.total_frames) {
                        render_audio_visualizer(vid.cur_frame++);
                        advanced = true;
                    }
                } else {
                    advanced = codec_video_next_frame(&vid);
                }
                if (!advanced) {
                    if (looping) { seek_to_frame(0); sync_audio_from_frame(); }
                    else { playing = false; sound_stop(); }
                }
                next_frame_ms = now + (uint64_t)interval;
                wait_ms = (long)interval;
            } else {
                wait_ms = (long)(next_frame_ms - now);
            }
        }

        struct gui_event e;
        if (ui_event(win, &e, wait_ms) <= 0) continue;
        if (e.type == EV_CLOSE) break;
        if (e.type == EV_MOUSE_DOWN && (e.buttons & 1)) {
            if (ui_hit(btn_prev(), e.x, e.y) && nfiles > 1) { cur_idx = (cur_idx + nfiles - 1) % nfiles; open_current(); next_frame_ms = uptime_ms(); }
            else if (ui_hit(btn_next(), e.x, e.y) && nfiles > 1) { cur_idx = (cur_idx + 1) % nfiles; open_current(); next_frame_ms = uptime_ms(); }
            else if (ui_hit(btn_play(), e.x, e.y)) {
                if (!playing && vid.cur_frame >= vid.total_frames) seek_to_frame(0);
                playing = !playing;
                sync_audio_from_frame();
                next_frame_ms = uptime_ms();
            } else if (ui_hit(btn_rew(), e.x, e.y)) {
                seek_to_frame(0);
                sync_audio_from_frame();
                next_frame_ms = uptime_ms();
            } else if (ui_hit(btn_loop(), e.x, e.y)) {
                looping = !looping;
            } else if (ui_hit(btn_spd(), e.x, e.y)) {
                speed_idx = (speed_idx + 1) % 3;
                sync_audio_from_frame();
            } else if (ui_hit(bar_scrub(), e.x, e.y)) {
                scrubbing = true;
                sound_stop();
                seek_to_x(e.x);
            } else if (e.y > TOP_H && e.y < win->h - BOT_H) {
                playing = !playing;
                sync_audio_from_frame();
                next_frame_ms = uptime_ms();
            }
        } else if (e.type == EV_MOUSE_MOVE && scrubbing && (e.buttons & 1)) {
            seek_to_x(e.x);
        } else if (e.type == EV_MOUSE_UP) {
            if (scrubbing) { scrubbing = false; sync_audio_from_frame(); }
            next_frame_ms = uptime_ms();
        } else if (e.type == EV_KEY) {
            if (e.key == KEY_ESC) break;
            if (e.key == KEY_CHAR && e.ch == ' ') {
                if (!playing && vid.cur_frame >= vid.total_frames) seek_to_frame(0);
                playing = !playing;
                sync_audio_from_frame();
                next_frame_ms = uptime_ms();
            } else if (e.key == KEY_LEFT && vid.canvas) {
                seek_to_frame(vid.cur_frame - 16);
                sync_audio_from_frame();
            } else if (e.key == KEY_RIGHT && vid.canvas) {
                seek_to_frame(vid.cur_frame + 14);
                sync_audio_from_frame();
            }
        }
    }
    close_media();
    ui_close(win);
    return 0;
}
