/* =============================================================================
 *  TLS 1.3 istemcisi (RFC 8446) ve kriptografi - sifirdan, dis bagimlilik yok
 *
 *  SHA-256 / HMAC / HKDF, X25519 (RFC 7748), ChaCha20-Poly1305 (RFC 8439),
 *  AES-128-GCM (FIPS 197 + SP 800-38D). Kayan nokta kullanilmaz.
 * ============================================================================= */
#include "lum.h"
#include "tls.h"

/* ------------------------------------------------------------ SHA-256 */
static const uint32_t K256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};
#define ROR(x, n) ((x) >> (n) | (x) << (32 - (n)))

static void sha_block(uint32_t h[8], const uint8_t *p) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = hh + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K256[i] + w[i];
        uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

void sha256_init(sha256_ctx *c) {
    static const uint32_t iv[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memcpy(c->h, iv, sizeof iv);
    c->len = 0;
}

void sha256_update(sha256_ctx *c, const void *data, size_t len) {
    const uint8_t *p = data;
    while (len) {
        size_t used = c->len % 64, take = 64 - used < len ? 64 - used : len;
        memcpy(c->buf + used, p, take);
        c->len += take;
        p += take;
        len -= take;
        if (c->len % 64 == 0) sha_block(c->h, c->buf);
    }
}

void sha256_final(const sha256_ctx *in, uint8_t out[32]) {
    sha256_ctx c = *in;
    uint64_t bits = c.len * 8;
    uint8_t pad = 0x80;
    sha256_update(&c, &pad, 1);
    uint8_t z = 0;
    while (c.len % 64 != 56) sha256_update(&c, &z, 1);
    uint8_t l[8];
    for (int i = 0; i < 8; i++) l[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha256_update(&c, l, 8);
    for (int i = 0; i < 8; i++) {
        out[i * 4] = (uint8_t)(c.h[i] >> 24); out[i * 4 + 1] = (uint8_t)(c.h[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(c.h[i] >> 8); out[i * 4 + 3] = (uint8_t)c.h[i];
    }
}

void hmac_sha256(const uint8_t *key, size_t klen, const void *msg, size_t mlen, uint8_t out[32]) {
    uint8_t k[64], t[32];
    memset(k, 0, 64);
    if (klen > 64) { sha256_ctx c; sha256_init(&c); sha256_update(&c, key, klen); sha256_final(&c, k); }
    else memcpy(k, key, klen);
    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; i++) { ipad[i] = k[i] ^ 0x36; opad[i] = k[i] ^ 0x5c; }
    sha256_ctx c;
    sha256_init(&c); sha256_update(&c, ipad, 64); sha256_update(&c, msg, mlen); sha256_final(&c, t);
    sha256_init(&c); sha256_update(&c, opad, 64); sha256_update(&c, t, 32); sha256_final(&c, out);
}

/* HKDF-Expand-Label (TLS 1.3), cikti <= 32 bayt */
static void hkdf_label(const uint8_t secret[32], const char *label, const uint8_t *ctx, int clen, uint8_t *out, int olen) {
    uint8_t info[128];
    int n = 0, ll = (int)strlen(label);
    info[n++] = 0; info[n++] = (uint8_t)olen;
    info[n++] = (uint8_t)(6 + ll);
    memcpy(info + n, "tls13 ", 6); n += 6;
    memcpy(info + n, label, (size_t)ll); n += ll;
    info[n++] = (uint8_t)clen;
    if (clen) { memcpy(info + n, ctx, (size_t)clen); n += clen; }
    info[n++] = 1;
    uint8_t t[32];
    hmac_sha256(secret, 32, info, (size_t)n, t);
    memcpy(out, t, (size_t)olen);
}

/* ------------------------------------------------------------ X25519 (TweetNaCl tarzi, 16 x 16 bit uzuv) */
typedef int64_t gf[16];
static const gf G121665 = {0xDB41, 1};

static void car(gf o) {
    for (int i = 0; i < 16; i++) {
        o[i] += (int64_t)1 << 16;
        int64_t c = o[i] >> 16;
        if (i < 15) o[i + 1] += c - 1; else o[0] += 38 * (c - 1);
        o[i] -= c << 16;
    }
}
static void sel(gf p, gf q, int b) {
    int64_t c = ~(int64_t)(b - 1);
    for (int i = 0; i < 16; i++) { int64_t t = c & (p[i] ^ q[i]); p[i] ^= t; q[i] ^= t; }
}
static void pack(uint8_t *o, const gf n) {
    gf m, t;
    for (int i = 0; i < 16; i++) t[i] = n[i];
    car(t); car(t); car(t);
    for (int j = 0; j < 2; j++) {
        m[0] = t[0] - 0xffed;
        for (int i = 1; i < 15; i++) { m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1); m[i - 1] &= 0xffff; }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        int b = (int)((m[15] >> 16) & 1);
        m[14] &= 0xffff;
        sel(t, m, 1 - b);
    }
    for (int i = 0; i < 16; i++) { o[2 * i] = (uint8_t)(t[i] & 0xff); o[2 * i + 1] = (uint8_t)(t[i] >> 8); }
}
static void unpack(gf o, const uint8_t *n) {
    for (int i = 0; i < 16; i++) o[i] = n[2 * i] + ((int64_t)n[2 * i + 1] << 8);
    o[15] &= 0x7fff;
}
static void A(gf o, const gf a, const gf b) { for (int i = 0; i < 16; i++) o[i] = a[i] + b[i]; }
static void Z(gf o, const gf a, const gf b) { for (int i = 0; i < 16; i++) o[i] = a[i] - b[i]; }
static void M(gf o, const gf a, const gf b) {
    int64_t t[31];
    for (int i = 0; i < 31; i++) t[i] = 0;
    for (int i = 0; i < 16; i++) for (int j = 0; j < 16; j++) t[i + j] += a[i] * b[j];
    for (int i = 0; i < 15; i++) t[i] += 38 * t[i + 16];
    for (int i = 0; i < 16; i++) o[i] = t[i];
    car(o); car(o);
}
static void S(gf o, const gf a) { M(o, a, a); }
static void inv(gf o, const gf i) {
    gf c;
    for (int a = 0; a < 16; a++) c[a] = i[a];
    for (int a = 253; a >= 0; a--) { S(c, c); if (a != 2 && a != 4) M(c, c, i); }
    for (int a = 0; a < 16; a++) o[a] = c[a];
}

void x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32]) {
    uint8_t z[32];
    int64_t r;
    gf x, a, b, c, d, e, f;
    for (int i = 0; i < 31; i++) z[i] = scalar[i];
    z[31] = (uint8_t)((scalar[31] & 127) | 64);
    z[0] &= 248;
    unpack(x, point);
    for (int i = 0; i < 16; i++) { b[i] = x[i]; d[i] = a[i] = c[i] = 0; }
    a[0] = d[0] = 1;
    for (int i = 254; i >= 0; --i) {
        r = (z[i >> 3] >> (i & 7)) & 1;
        sel(a, b, (int)r); sel(c, d, (int)r);
        A(e, a, c); Z(a, a, c); A(c, b, d); Z(b, b, d);
        S(d, e); S(f, a); M(a, c, a); M(c, b, e);
        A(e, a, c); Z(a, a, c); S(b, a); Z(c, d, f);
        M(a, c, G121665); A(a, a, d); M(c, c, a); M(a, d, f);
        M(d, b, x); S(b, e);
        sel(a, b, (int)r); sel(c, d, (int)r);
    }
    inv(c, c);
    M(a, a, c);
    pack(out, a);
}

void x25519_base(uint8_t out[32], const uint8_t scalar[32]) {
    static const uint8_t nine[32] = {9};
    x25519(out, scalar, nine);
}

/* ------------------------------------------------------------ ChaCha20-Poly1305 */
#define ROTL(x, n) ((x) << (n) | (x) >> (32 - (n)))
#define QR(a, b, c, d) a += b; d ^= a; d = ROTL(d, 16); c += d; b ^= c; b = ROTL(b, 12); \
                       a += b; d ^= a; d = ROTL(d, 8);  c += d; b ^= c; b = ROTL(b, 7)

static uint32_t le32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void wle32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

static void chacha_block(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12], uint8_t out[64]) {
    uint32_t s[16], x[16];
    s[0] = 0x61707865; s[1] = 0x3320646e; s[2] = 0x79622d32; s[3] = 0x6b206574;
    for (int i = 0; i < 8; i++) s[4 + i] = le32(key + 4 * i);
    s[12] = counter;
    for (int i = 0; i < 3; i++) s[13 + i] = le32(nonce + 4 * i);
    for (int i = 0; i < 16; i++) x[i] = s[i];
    for (int i = 0; i < 10; i++) {
        QR(x[0], x[4], x[8], x[12]); QR(x[1], x[5], x[9], x[13]); QR(x[2], x[6], x[10], x[14]); QR(x[3], x[7], x[11], x[15]);
        QR(x[0], x[5], x[10], x[15]); QR(x[1], x[6], x[11], x[12]); QR(x[2], x[7], x[8], x[13]); QR(x[3], x[4], x[9], x[14]);
    }
    for (int i = 0; i < 16; i++) wle32(out + 4 * i, x[i] + s[i]);
}

static void chacha_xor(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12], uint8_t *buf, size_t len) {
    uint8_t ks[64];
    for (size_t off = 0; off < len; off += 64, counter++) {
        chacha_block(key, counter, nonce, ks);
        size_t n = len - off < 64 ? len - off : 64;
        for (size_t i = 0; i < n; i++) buf[off + i] ^= ks[i];
    }
}

/* Poly1305 (26 bitlik uzuvlar) */
struct poly { uint32_t r[5], h[5], pad[4]; };

static void poly_init(struct poly *p, const uint8_t key[32]) {
    p->r[0] = le32(key) & 0x3ffffff;
    p->r[1] = (le32(key + 3) >> 2) & 0x3ffff03;
    p->r[2] = (le32(key + 6) >> 4) & 0x3ffc0ff;
    p->r[3] = (le32(key + 9) >> 6) & 0x3f03fff;
    p->r[4] = (le32(key + 12) >> 8) & 0x00fffff;
    for (int i = 0; i < 5; i++) p->h[i] = 0;
    for (int i = 0; i < 4; i++) p->pad[i] = le32(key + 16 + 4 * i);
}

static void poly_blocks(struct poly *p, const uint8_t *m, size_t len, uint32_t hibit) {
    uint32_t r0 = p->r[0], r1 = p->r[1], r2 = p->r[2], r3 = p->r[3], r4 = p->r[4];
    uint32_t s1 = r1 * 5, s2 = r2 * 5, s3 = r3 * 5, s4 = r4 * 5;
    uint32_t h0 = p->h[0], h1 = p->h[1], h2 = p->h[2], h3 = p->h[3], h4 = p->h[4];
    while (len >= 16) {
        h0 += le32(m) & 0x3ffffff;
        h1 += (le32(m + 3) >> 2) & 0x3ffffff;
        h2 += (le32(m + 6) >> 4) & 0x3ffffff;
        h3 += (le32(m + 9) >> 6) & 0x3ffffff;
        h4 += (le32(m + 12) >> 8) | hibit;
        uint64_t d0 = (uint64_t)h0 * r0 + (uint64_t)h1 * s4 + (uint64_t)h2 * s3 + (uint64_t)h3 * s2 + (uint64_t)h4 * s1;
        uint64_t d1 = (uint64_t)h0 * r1 + (uint64_t)h1 * r0 + (uint64_t)h2 * s4 + (uint64_t)h3 * s3 + (uint64_t)h4 * s2;
        uint64_t d2 = (uint64_t)h0 * r2 + (uint64_t)h1 * r1 + (uint64_t)h2 * r0 + (uint64_t)h3 * s4 + (uint64_t)h4 * s3;
        uint64_t d3 = (uint64_t)h0 * r3 + (uint64_t)h1 * r2 + (uint64_t)h2 * r1 + (uint64_t)h3 * r0 + (uint64_t)h4 * s4;
        uint64_t d4 = (uint64_t)h0 * r4 + (uint64_t)h1 * r3 + (uint64_t)h2 * r2 + (uint64_t)h3 * r1 + (uint64_t)h4 * r0;
        uint32_t c = (uint32_t)(d0 >> 26); h0 = (uint32_t)d0 & 0x3ffffff;
        d1 += c; c = (uint32_t)(d1 >> 26); h1 = (uint32_t)d1 & 0x3ffffff;
        d2 += c; c = (uint32_t)(d2 >> 26); h2 = (uint32_t)d2 & 0x3ffffff;
        d3 += c; c = (uint32_t)(d3 >> 26); h3 = (uint32_t)d3 & 0x3ffffff;
        d4 += c; c = (uint32_t)(d4 >> 26); h4 = (uint32_t)d4 & 0x3ffffff;
        h0 += c * 5; c = h0 >> 26; h0 &= 0x3ffffff; h1 += c;
        m += 16;
        len -= 16;
    }
    p->h[0] = h0; p->h[1] = h1; p->h[2] = h2; p->h[3] = h3; p->h[4] = h4;
}

static void poly_update_padded(struct poly *p, const uint8_t *m, size_t len) {
    size_t full = len & ~(size_t)15;
    poly_blocks(p, m, full, 1u << 24);
    if (len > full) {
        uint8_t b[16];
        memset(b, 0, 16);
        memcpy(b, m + full, len - full);
        poly_blocks(p, b, 16, 1u << 24);
    }
}

static void poly_finish(struct poly *p, uint8_t tag[16]) {
    uint32_t h0 = p->h[0], h1 = p->h[1], h2 = p->h[2], h3 = p->h[3], h4 = p->h[4], c;
    c = h1 >> 26; h1 &= 0x3ffffff; h2 += c;
    c = h2 >> 26; h2 &= 0x3ffffff; h3 += c;
    c = h3 >> 26; h3 &= 0x3ffffff; h4 += c;
    c = h4 >> 26; h4 &= 0x3ffffff; h0 += c * 5;
    c = h0 >> 26; h0 &= 0x3ffffff; h1 += c;
    uint32_t g0 = h0 + 5; c = g0 >> 26; g0 &= 0x3ffffff;
    uint32_t g1 = h1 + c; c = g1 >> 26; g1 &= 0x3ffffff;
    uint32_t g2 = h2 + c; c = g2 >> 26; g2 &= 0x3ffffff;
    uint32_t g3 = h3 + c; c = g3 >> 26; g3 &= 0x3ffffff;
    uint32_t g4 = h4 + c - (1u << 26);
    uint32_t mask = (g4 >> 31) - 1;
    g0 &= mask; g1 &= mask; g2 &= mask; g3 &= mask; g4 &= mask;
    mask = ~mask;
    h0 = (h0 & mask) | g0; h1 = (h1 & mask) | g1; h2 = (h2 & mask) | g2; h3 = (h3 & mask) | g3; h4 = (h4 & mask) | g4;
    h0 = (h0 | (h1 << 26)) & 0xffffffff;
    h1 = ((h1 >> 6) | (h2 << 20)) & 0xffffffff;
    h2 = ((h2 >> 12) | (h3 << 14)) & 0xffffffff;
    h3 = ((h3 >> 18) | (h4 << 8)) & 0xffffffff;
    uint64_t f = (uint64_t)h0 + p->pad[0]; h0 = (uint32_t)f;
    f = (uint64_t)h1 + p->pad[1] + (f >> 32); h1 = (uint32_t)f;
    f = (uint64_t)h2 + p->pad[2] + (f >> 32); h2 = (uint32_t)f;
    f = (uint64_t)h3 + p->pad[3] + (f >> 32); h3 = (uint32_t)f;
    wle32(tag, h0); wle32(tag + 4, h1); wle32(tag + 8, h2); wle32(tag + 12, h3);
}

static void chachapoly_tag(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t alen,
                           const uint8_t *ct, size_t clen, uint8_t tag[16]) {
    uint8_t pk[64];
    chacha_block(key, 0, nonce, pk);
    struct poly p;
    poly_init(&p, pk);
    poly_update_padded(&p, aad, alen);
    poly_update_padded(&p, ct, clen);
    uint8_t l[16];
    for (int i = 0; i < 8; i++) { l[i] = (uint8_t)((uint64_t)alen >> (8 * i)); l[8 + i] = (uint8_t)((uint64_t)clen >> (8 * i)); }
    poly_blocks(&p, l, 16, 1u << 24);
    poly_finish(&p, tag);
}

/* ------------------------------------------------------------ AES-128-GCM */
static const uint8_t SBOX[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16,
};

static uint8_t xt(uint8_t x) { return (uint8_t)((x << 1) ^ ((x >> 7) * 0x1b)); }

static void aes_expand(const uint8_t key[16], uint8_t rk[176]) {
    memcpy(rk, key, 16);
    uint8_t rcon = 1;
    for (int i = 16; i < 176; i += 4) {
        uint8_t t[4] = {rk[i - 4], rk[i - 3], rk[i - 2], rk[i - 1]};
        if (i % 16 == 0) {
            uint8_t u = t[0];
            t[0] = SBOX[t[1]] ^ rcon; t[1] = SBOX[t[2]]; t[2] = SBOX[t[3]]; t[3] = SBOX[u];
            rcon = xt(rcon);
        }
        for (int k = 0; k < 4; k++) rk[i + k] = rk[i - 16 + k] ^ t[k];
    }
}

static void aes_encrypt(const uint8_t rk[176], const uint8_t in[16], uint8_t out[16]) {
    uint8_t s[16];
    for (int i = 0; i < 16; i++) s[i] = in[i] ^ rk[i];
    for (int r = 1; r <= 10; r++) {
        uint8_t t[16];
        for (int i = 0; i < 16; i++) t[i] = SBOX[s[(i + 4 * (i % 4)) % 16]];   /* SubBytes + ShiftRows */
        if (r < 10)
            for (int c = 0; c < 4; c++) {                                     /* MixColumns */
                uint8_t *a = t + 4 * c, a0 = a[0], a1 = a[1], a2 = a[2], a3 = a[3], x = a0 ^ a1 ^ a2 ^ a3;
                a[0] ^= x ^ xt(a0 ^ a1); a[1] ^= x ^ xt(a1 ^ a2); a[2] ^= x ^ xt(a2 ^ a3); a[3] ^= x ^ xt(a3 ^ a0);
            }
        for (int i = 0; i < 16; i++) s[i] = t[i] ^ rk[16 * r + i];
    }
    memcpy(out, s, 16);
}

/* GF(2^128) carpimi (GCM bit sirasi) */
static void gmul(uint8_t x[16], const uint8_t h[16]) {
    uint8_t z[16] = {0}, v[16];
    memcpy(v, h, 16);
    for (int i = 0; i < 128; i++) {
        if (x[i >> 3] & (0x80 >> (i & 7))) for (int k = 0; k < 16; k++) z[k] ^= v[k];
        int lsb = v[15] & 1;
        for (int k = 15; k > 0; k--) v[k] = (uint8_t)((v[k] >> 1) | (v[k - 1] << 7));
        v[0] >>= 1;
        if (lsb) v[0] ^= 0xe1;
    }
    memcpy(x, z, 16);
}

static void ghash(const uint8_t h[16], const uint8_t *aad, size_t alen, const uint8_t *ct, size_t clen, uint8_t out[16]) {
    uint8_t y[16] = {0};
    for (size_t off = 0; off < alen; off += 16) {
        for (size_t i = 0; i < 16 && off + i < alen; i++) y[i] ^= aad[off + i];
        gmul(y, h);
    }
    for (size_t off = 0; off < clen; off += 16) {
        for (size_t i = 0; i < 16 && off + i < clen; i++) y[i] ^= ct[off + i];
        gmul(y, h);
    }
    uint8_t l[16];
    for (int i = 0; i < 8; i++) { l[7 - i] = (uint8_t)(((uint64_t)alen * 8) >> (8 * i)); l[15 - i] = (uint8_t)(((uint64_t)clen * 8) >> (8 * i)); }
    for (int i = 0; i < 16; i++) y[i] ^= l[i];
    gmul(y, h);
    memcpy(out, y, 16);
}

static void gcm_ctr(const uint8_t rk[176], const uint8_t iv[12], uint8_t *buf, size_t len) {
    uint8_t ctr[16], ks[16];
    memcpy(ctr, iv, 12);
    uint32_t n = 2;                         /* J0 + 1 */
    for (size_t off = 0; off < len; off += 16, n++) {
        ctr[12] = (uint8_t)(n >> 24); ctr[13] = (uint8_t)(n >> 16); ctr[14] = (uint8_t)(n >> 8); ctr[15] = (uint8_t)n;
        aes_encrypt(rk, ctr, ks);
        size_t k = len - off < 16 ? len - off : 16;
        for (size_t i = 0; i < k; i++) buf[off + i] ^= ks[i];
    }
}

static void gcm_tag(const uint8_t rk[176], const uint8_t iv[12], const uint8_t *aad, size_t alen,
                    const uint8_t *ct, size_t clen, uint8_t tag[16]) {
    uint8_t h[16] = {0}, j0[16], ek[16];
    aes_encrypt(rk, h, h);
    ghash(h, aad, alen, ct, clen, tag);
    memcpy(j0, iv, 12);
    j0[12] = j0[13] = j0[14] = 0; j0[15] = 1;
    aes_encrypt(rk, j0, ek);
    for (int i = 0; i < 16; i++) tag[i] ^= ek[i];
}

/* ------------------------------------------------------------ TLS 1.3 */
enum { CS_AES128 = 0x1301, CS_CHACHA = 0x1303 };

struct dir_keys { uint8_t key[32], iv[12], rk[176]; uint64_t seq; };

struct tls {
    int sock, suite;
    struct dir_keys rd, wr;
    uint8_t rbuf[16384 + 512];             /* ag okuma tamponu */
    int rhead, rtail;
    uint8_t app[16384 + 256];               /* cozulmus uygulama verisi */
    int ahead, atail;
    bool eof, verified;
    char issuer[64];
    char root_ca[64];
};

static int net_read_exact(struct tls *t, uint8_t *dst, int n) {
    int got = 0;
    while (got < n) {
        if (t->rhead == t->rtail) {
            long r = tcp_recv(t->sock, t->rbuf, sizeof t->rbuf);
            if (r <= 0) return -1;
            t->rhead = 0;
            t->rtail = (int)r;
        }
        int k = t->rtail - t->rhead < n - got ? t->rtail - t->rhead : n - got;
        memcpy(dst + got, t->rbuf + t->rhead, (size_t)k);
        t->rhead += k;
        got += k;
    }
    return 0;
}

static void set_keys(struct tls *t, struct dir_keys *k, const uint8_t secret[32]) {
    int klen = t->suite == CS_AES128 ? 16 : 32;
    hkdf_label(secret, "key", 0, 0, k->key, klen);
    hkdf_label(secret, "iv", 0, 0, k->iv, 12);
    if (t->suite == CS_AES128) aes_expand(k->key, k->rk);
    k->seq = 0;
}

static void nonce_for(struct dir_keys *k, uint8_t n[12]) {
    memcpy(n, k->iv, 12);
    for (int i = 0; i < 8; i++) n[11 - i] ^= (uint8_t)(k->seq >> (8 * i));
}

/* sifreli kayit yaz: plaintext + ic tur */
static int write_record(struct tls *t, uint8_t type, const uint8_t *data, int len) {
    static uint8_t rec[16384 + 64];
    int plen = len + 1;
    uint8_t *hdr = rec, *body = rec + 5;
    hdr[0] = 0x17; hdr[1] = 3; hdr[2] = 3; hdr[3] = (uint8_t)((plen + 16) >> 8); hdr[4] = (uint8_t)(plen + 16);
    memcpy(body, data, (size_t)len);
    body[len] = type;
    uint8_t nonce[12];
    nonce_for(&t->wr, nonce);
    if (t->suite == CS_CHACHA) {
        chacha_xor(t->wr.key, 1, nonce, body, (size_t)plen);
        chachapoly_tag(t->wr.key, nonce, hdr, 5, body, (size_t)plen, body + plen);
    } else {
        gcm_ctr(t->wr.rk, nonce, body, (size_t)plen);
        gcm_tag(t->wr.rk, nonce, hdr, 5, body, (size_t)plen, body + plen);
    }
    t->wr.seq++;
    return tcp_send(t->sock, rec, 5 + plen + 16) < 0 ? -1 : 0;
}

/* bir kayit oku. sifreliyse coz; *type = gercek icerik turu. donus: uzunluk */
static int read_record(struct tls *t, uint8_t *out, uint8_t *type, bool encrypted) {
    uint8_t hdr[5];
    if (net_read_exact(t, hdr, 5) < 0) return -1;
    int len = hdr[3] << 8 | hdr[4];
    if (len > 16384 + 256) return -1;
    if (net_read_exact(t, out, len) < 0) return -1;
    *type = hdr[0];
    if (hdr[0] == 0x14) return 0;                                   /* uyumluluk CCS: yok say */
    if (!encrypted || hdr[0] != 0x17) return len;
    if (len < 17) return -1;
    int clen = len - 16;
    uint8_t nonce[12], tag[16];
    nonce_for(&t->rd, nonce);
    if (t->suite == CS_CHACHA) {
        chachapoly_tag(t->rd.key, nonce, hdr, 5, out, (size_t)clen, tag);
        chacha_xor(t->rd.key, 1, nonce, out, (size_t)clen);
    } else {
        gcm_tag(t->rd.rk, nonce, hdr, 5, out, (size_t)clen, tag);
        gcm_ctr(t->rd.rk, nonce, out, (size_t)clen);
    }
    uint8_t diff = 0;
    for (int i = 0; i < 16; i++) diff |= (uint8_t)(tag[i] ^ out[clen + i]);
    if (diff) return -2;                                            /* butunluk hatasi */
    t->rd.seq++;
    while (clen > 0 && out[clen - 1] == 0) clen--;                  /* dolgu */
    if (clen == 0) return -1;
    *type = out[clen - 1];
    return clen - 1;
}

static void put16(uint8_t *p, int v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }

tls_t *tls_connect(int sock, const char *host, char *err, int errlen) {
    return tls_connect_ex(sock, host, true, err, errlen);
}

tls_t *tls_connect_ex(int sock, const char *host, bool verify, char *err, int errlen) {
    struct tls *t = malloc(sizeof *t);
    if (!t) { snprintf(err, (size_t)errlen, "bellek yok"); return 0; }
    memset(t, 0, sizeof *t);
    t->sock = sock;

    uint8_t priv[32], pub[32], rnd[32], sid[32];
    getrandom(priv, 32);
    getrandom(rnd, 32);
    getrandom(sid, 32);
    x25519_base(pub, priv);

    /* ---- ClientHello */
    static uint8_t ch[1024];
    int n = 0, hl = (int)strlen(host);
    ch[n++] = 1; n += 3;                                    /* tur + uzunluk (sonra) */
    ch[n++] = 3; ch[n++] = 3;
    memcpy(ch + n, rnd, 32); n += 32;
    ch[n++] = 32; memcpy(ch + n, sid, 32); n += 32;
    put16(ch + n, 4); n += 2;
    put16(ch + n, CS_AES128); n += 2;
    put16(ch + n, CS_CHACHA); n += 2;
    ch[n++] = 1; ch[n++] = 0;
    int ext_len_at = n;
    n += 2;
    /* server_name */
    put16(ch + n, 0); put16(ch + n + 2, hl + 5); put16(ch + n + 4, hl + 3); ch[n + 6] = 0; put16(ch + n + 7, hl);
    memcpy(ch + n + 9, host, (size_t)hl); n += 9 + hl;
    /* supported_groups: x25519 */
    static const uint8_t groups[] = {0, 10, 0, 4, 0, 2, 0, 0x1d};
    memcpy(ch + n, groups, sizeof groups); n += sizeof groups;
    /* signature_algorithms */
    static const uint8_t sigs[] = {0, 13, 0, 20, 0, 18, 4, 3, 8, 4, 4, 1, 5, 3, 8, 5, 5, 1, 8, 6, 6, 1, 8, 7};
    memcpy(ch + n, sigs, sizeof sigs); n += sizeof sigs;
    /* key_share */
    put16(ch + n, 51); put16(ch + n + 2, 38); put16(ch + n + 4, 36); put16(ch + n + 6, 0x1d); put16(ch + n + 8, 32);
    memcpy(ch + n + 10, pub, 32); n += 42;
    /* supported_versions: TLS 1.3 */
    static const uint8_t vers[] = {0, 43, 0, 3, 2, 3, 4};
    memcpy(ch + n, vers, sizeof vers); n += sizeof vers;
    /* psk_key_exchange_modes (bazi sunucular ister) */
    static const uint8_t pskm[] = {0, 45, 0, 2, 1, 1};
    memcpy(ch + n, pskm, sizeof pskm); n += sizeof pskm;
    /* ALPN: http/1.1 */
    static const uint8_t alpn[] = {0, 16, 0, 11, 0, 9, 8, 'h', 't', 't', 'p', '/', '1', '.', '1'};
    memcpy(ch + n, alpn, sizeof alpn); n += sizeof alpn;
    put16(ch + ext_len_at, n - ext_len_at - 2);
    ch[1] = (uint8_t)((n - 4) >> 16); ch[2] = (uint8_t)((n - 4) >> 8); ch[3] = (uint8_t)(n - 4);

    sha256_ctx tr;
    sha256_init(&tr);
    sha256_update(&tr, ch, (size_t)n);
    uint8_t rec[5] = {0x16, 3, 1, (uint8_t)(n >> 8), (uint8_t)n};
    if (tcp_send(sock, rec, 5) < 0 || tcp_send(sock, ch, n) < 0) { snprintf(err, (size_t)errlen, "gonderilemedi"); free(t); return 0; }

    /* ---- ServerHello */
    static uint8_t buf[16384 + 512];
    uint8_t type;
    int len = read_record(t, buf, &type, false);
    if (len < 0) { snprintf(err, (size_t)errlen, "sunucu yanit vermedi"); free(t); return 0; }
    if (type == 0x15) { snprintf(err, (size_t)errlen, "sunucu reddetti (uyari %d)", len >= 2 ? buf[1] : 0); free(t); return 0; }
    if (type != 0x16 || buf[0] != 2 || len < 44) { snprintf(err, (size_t)errlen, "beklenmeyen el sikisma"); free(t); return 0; }
    int shlen = buf[1] << 16 | buf[2] << 8 | buf[3];
    if (shlen + 4 > len) { snprintf(err, (size_t)errlen, "ServerHello bolunmus"); free(t); return 0; }
    static const uint8_t hrr[32] = {0xCF,0x21,0xAD,0x74,0xE5,0x9A,0x61,0x11,0xBE,0x1D,0x8C,0x02,0x1E,0x65,0xB8,0x91,
                                    0xC2,0xA2,0x11,0x16,0x7A,0xBB,0x8C,0x5E,0x07,0x9E,0x09,0xE2,0xC8,0xA8,0x33,0x9C};
    if (!memcmp(buf + 6, hrr, 32)) { snprintf(err, (size_t)errlen, "sunucu X25519 desteklemiyor"); free(t); return 0; }
    int p = 4 + 2 + 32;
    p += 1 + buf[p];                                                /* oturum kimligi */
    t->suite = buf[p] << 8 | buf[p + 1];
    p += 3;
    int eend = p + 2 + (buf[p] << 8 | buf[p + 1]);
    p += 2;
    uint8_t spub[32];
    bool have_key = false, v13 = false;
    while (p + 4 <= eend && eend <= shlen + 4) {
        int et = buf[p] << 8 | buf[p + 1], el = buf[p + 2] << 8 | buf[p + 3];
        if (et == 43 && el == 2 && buf[p + 4] == 3 && buf[p + 5] == 4) v13 = true;
        if (et == 51 && el >= 36 && (buf[p + 4] << 8 | buf[p + 5]) == 0x1d) { memcpy(spub, buf + p + 8, 32); have_key = true; }
        p += 4 + el;
    }
    if (!v13) { snprintf(err, (size_t)errlen, "sunucu TLS 1.3 desteklemiyor"); free(t); return 0; }
    if (!have_key || (t->suite != CS_AES128 && t->suite != CS_CHACHA)) { snprintf(err, (size_t)errlen, "desteklenmeyen sifre takimi"); free(t); return 0; }
    sha256_update(&tr, buf, (size_t)(shlen + 4));

    /* ---- anahtar takvimi */
    uint8_t zero[32] = {0}, early[32], derived[32], shared[32], hs[32], th[32], chs[32], shs[32], empty[32];
    sha256_ctx e;
    sha256_init(&e);
    sha256_final(&e, empty);
    hmac_sha256(zero, 32, zero, 32, early);
    hkdf_label(early, "derived", empty, 32, derived, 32);
    x25519(shared, priv, spub);
    hmac_sha256(derived, 32, shared, 32, hs);
    sha256_final(&tr, th);
    hkdf_label(hs, "c hs traffic", th, 32, chs, 32);
    hkdf_label(hs, "s hs traffic", th, 32, shs, 32);
    set_keys(t, &t->rd, shs);
    set_keys(t, &t->wr, chs);

    /* ---- sifreli el sikisma: EncryptedExtensions, Certificate, CertificateVerify, Finished */
    static uint8_t hsbuf[65536];
    static struct tls_cert_ctx cctx;
    int hn = 0;
    bool done = false, got_cert = false, got_cv = false;
    while (!done) {
        len = read_record(t, buf, &type, true);
        if (len == -2) { snprintf(err, (size_t)errlen, "sifre cozulemedi (butunluk hatasi)"); free(t); return 0; }
        if (len < 0) { snprintf(err, (size_t)errlen, "el sikisma yarida kaldi"); free(t); return 0; }
        if (type == 0x15) { snprintf(err, (size_t)errlen, "sunucu uyarisi %d", len >= 2 ? buf[1] : 0); free(t); return 0; }
        if (type != 0x16) continue;
        if (hn + len > (int)sizeof hsbuf) { snprintf(err, (size_t)errlen, "sertifika cok buyuk"); free(t); return 0; }
        memcpy(hsbuf + hn, buf, (size_t)len);
        hn += len;
        int off = 0;
        while (hn - off >= 4) {
            int mt = hsbuf[off], ml = hsbuf[off + 1] << 16 | hsbuf[off + 2] << 8 | hsbuf[off + 3];
            if (hn - off < 4 + ml) break;
            if (mt == 11 && verify) {                               /* sunucu Certificate */
                if (tls_x509_verify_chain(hsbuf + off + 4, (size_t)ml, host, time(), &cctx, err, errlen) < 0) {
                    free(t); return 0;
                }
                got_cert = true;
            } else if (mt == 15 && verify) {                        /* sunucu CertificateVerify */
                if (!got_cert) { snprintf(err, (size_t)errlen, "sertifika eksik"); free(t); return 0; }
                sha256_final(&tr, th);
                if (tls_x509_verify_cv(&cctx, th, hsbuf + off + 4, (size_t)ml, err, errlen) < 0) {
                    free(t); return 0;
                }
                got_cv = true;
                t->verified = true;
                snprintf(t->issuer, sizeof t->issuer, "%s", cctx.issuer);
                snprintf(t->root_ca, sizeof t->root_ca, "%s", cctx.root_ca);
            } else if (mt == 20) {                                  /* sunucu Finished */
                if (verify && (!got_cert || !got_cv)) {
                    snprintf(err, (size_t)errlen, "sunucu sertifika kaniti gondermedi");
                    free(t); return 0;
                }
                uint8_t fk[32], exp[32];
                sha256_final(&tr, th);
                hkdf_label(shs, "finished", 0, 0, fk, 32);
                hmac_sha256(fk, 32, th, 32, exp);
                if (ml != 32 || memcmp(exp, hsbuf + off + 4, 32)) { snprintf(err, (size_t)errlen, "Finished dogrulanamadi"); free(t); return 0; }
                done = true;
            }
            sha256_update(&tr, hsbuf + off, (size_t)(4 + ml));
            off += 4 + ml;
            if (done) break;
        }
        memmove(hsbuf, hsbuf + off, (size_t)(hn - off));
        hn -= off;
    }

    /* ---- uygulama anahtarlari + istemci Finished */
    uint8_t d2[32], master[32], cap[32], sap[32], fk[32], fin[36];
    hkdf_label(hs, "derived", empty, 32, d2, 32);
    hmac_sha256(d2, 32, zero, 32, master);
    sha256_final(&tr, th);
    hkdf_label(master, "c ap traffic", th, 32, cap, 32);
    hkdf_label(master, "s ap traffic", th, 32, sap, 32);
    hkdf_label(chs, "finished", 0, 0, fk, 32);
    fin[0] = 20; fin[1] = 0; fin[2] = 0; fin[3] = 32;
    hmac_sha256(fk, 32, th, 32, fin + 4);
    static const uint8_t ccs[6] = {0x14, 3, 3, 0, 1, 1};
    tcp_send(sock, ccs, 6);
    if (write_record(t, 0x16, fin, 36) < 0) { snprintf(err, (size_t)errlen, "Finished gonderilemedi"); free(t); return 0; }
    set_keys(t, &t->rd, sap);
    set_keys(t, &t->wr, cap);
    return t;
}

const char *tls_cipher_name(tls_t *t) { return t->suite == CS_CHACHA ? "TLS 1.3 ChaCha20-Poly1305" : "TLS 1.3 AES-128-GCM"; }
const char *tls_cert_issuer(tls_t *t) { return t ? t->issuer : ""; }
const char *tls_cert_root(tls_t *t)   { return t ? t->root_ca : ""; }
bool        tls_is_verified(tls_t *t) { return t && t->verified; }

long tls_write(tls_t *t, const void *buf, long n) {
    const uint8_t *p = buf;
    long done = 0;
    while (done < n) {
        int k = n - done > 16000 ? 16000 : (int)(n - done);
        if (write_record(t, 0x17, p + done, k) < 0) return done ? done : -1;
        done += k;
    }
    return done;
}

long tls_read(tls_t *t, void *buf, long n) {
    while (t->ahead == t->atail) {
        if (t->eof) return 0;
        uint8_t type;
        int len = read_record(t, t->app, &type, true);
        if (len < 0) { t->eof = true; return 0; }
        if (type == 0x15) { t->eof = true; return 0; }          /* close_notify */
        if (type == 0x17) { t->ahead = 0; t->atail = len; }
        /* 0x16: oturum bileti (NewSessionTicket) - yok say */
    }
    long k = t->atail - t->ahead < n ? t->atail - t->ahead : n;
    memcpy(buf, t->app + t->ahead, (size_t)k);
    t->ahead += (int)k;
    return k;
}

void tls_close(tls_t *t) {
    if (!t) return;
    static const uint8_t cn[2] = {1, 0};
    write_record(t, 0x15, cn, 2);
    free(t);
}
