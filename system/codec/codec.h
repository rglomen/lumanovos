/* LumanovOS Coklu Ortam Codec Kutuphanesi (system/codec)
 *
 *  Goruntu Cozuculer (sifir dis bagimlilik):
 *   - JPEG : Baseline DCT (SOF0/SOF1, DQT, DHT, SOS, 8x8 IDCT, 4:4:4 / 4:2:2 / 4:2:0 YCbCr -> RGB)
 *   - ICO  : Windows Icon / Cursor (coklu cozunurluk secimi, gomulu PNG ya da XOR+AND alfa maskeli DIB)
 *   - PNG  : RFC 2083 + RFC 1950/1951 Zlib/DEFLATE (sabit ve dinamik Huffman, 5 filtre, RGB/RGBA/Palet/Gri)
 *   - QOI  : Quite OK Image (24/32-bit kayipsiz)
 *   - BMP  : 24-bit ve 32-bit Windows Bitmap
 *   - TGA  : 24/32-bit Truevision Targa (ham ve RLE)
 *   - PPM  : P6 (RGB) ve P5 (Gri) Netpbm
 *
 *  Ses & Video Cozuculer:
 *   - WAV  : RIFF WAVE PCM (8/16/24/32-bit mono/stereo)
 *   - MP4  : ISO BMFF (ftyp/moov/trak/stbl/mdat: MJPEG/PNG/RAW video + PCM ses izi)
 *   - AVI  : RIFF AVI kapsayicisi (MJPEG ve 24/32-bit DIB kareleri + PCM ses)
 *   - LMV1 : Lumanov Motion Video (I-kare QOI-RLE + P-kare 8x8 skip/delta + aninda arama dizini) */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

enum {
    IMG_UNKNOWN = 0,
    IMG_PNG,
    IMG_JPEG,
    IMG_ICO,
    IMG_QOI,
    IMG_BMP,
    IMG_TGA,
    IMG_PPM,
    IMG_WEBP,
    IMG_GIF,
};

struct image_info {
    int         format;         /* IMG_* */
    int         width, height;
    int         channels;       /* kaynak kanal sayisi (1..4) */
    const char *format_name;
};

/* Bellekten goruntu coz: basariliysa malloc ile ayrilmis 0x00RRGGBB dizisi dondurur */
/* saydamlik zemini: solid=false -> dama tahtasi (varsayilan) */
void codec_set_matte(bool solid, uint32_t rgb);
/* SVG: dogal boyut ve ARGB cizim (W/H <= 0: dogal boyut) */
bool codec_svg_size(const char *s, size_t n, int *w, int *h);
uint32_t *codec_render_svg(const char *s, size_t n, int W, int H, uint32_t current_color);
void codec_set_keep_alpha(bool on);   /* PNG saydamligi korunur (0xAARRGGBB) */
uint32_t *codec_decode_image(const uint8_t *data, size_t size, struct image_info *info);

/* Dosya yolundan goruntu coz */
uint32_t *codec_load_image(const char *path, struct image_info *info, uint64_t *file_bytes);

/* Cift dogrusal (bilinear) olcekleme ile tuvale ciz */
void codec_blit_bilinear(uint32_t *dst, int dst_pitch, int clip_x0, int clip_y0, int clip_x1, int clip_y1,
                         int dx, int dy, int dw, int dh, const uint32_t *src, int sw, int sh);

/* ---- Ses (WAV PCM) ---- */
typedef struct {
    uint8_t    *pcm;            /* 8-bit isaretsiz ya da 16-bit isaretli LE PCM */
    uint32_t    bytes;
    uint32_t    rate;
    int         channels;       /* 1 veya 2 */
    int         bits;           /* 8 veya 16 */
    int         duration_ms;
    bool        owns_pcm;
} audio_t;

bool codec_decode_wav(const uint8_t *data, size_t size, audio_t *out);
bool codec_load_wav(const char *path, audio_t *out, uint64_t *file_bytes);
void codec_audio_close(audio_t *a);

/* ---- Video akisi ---- */
enum { VID_NONE = 0, VID_LMV1, VID_AVI, VID_MP4 };

typedef struct {
    int            kind;            /* VID_* */
    int            width, height;
    int            fps;
    int            total_frames;
    int            cur_frame;       /* bir sonraki okunacak kare (0..total_frames-1) */
    int            key_interval;
    int            subfmt;          /* alt bicim (0=DIB, 1=MJPEG, 2=PNG, 3=RAW24) */
    const uint8_t *raw;
    size_t         raw_size;
    bool           owns_raw;
    uint32_t      *offsets;         /* kare baslangic ofsetleri */
    uint32_t      *sizes;           /* kare bayt uzunluklari (MP4/MJPEG icin) */
    uint8_t       *ftypes;          /* 0 = I-frame, 1 = P-frame */
    uint32_t      *canvas;          /* mevcut cozulmus kare (width * height) */
    const char    *codec_name;
    /* gomulu ses izi (MP4 / AVI varsa) */
    uint8_t       *audio_pcm;
    uint32_t       audio_bytes;
    uint32_t       audio_rate;
    int            audio_channels;
    int            audio_bits;
} video_t;

bool codec_video_open_mem(video_t *v, const uint8_t *data, size_t size, bool take_ownership);
bool codec_video_open_file(video_t *v, const char *path, uint64_t *file_bytes);
bool codec_video_next_frame(video_t *v);            /* cur_frame'i cozer ve +1 ilerletir */
bool codec_video_seek(video_t *v, int frame_idx);   /* en yakin I-kareden hedef kareye sarar */
void codec_video_close(video_t *v);
