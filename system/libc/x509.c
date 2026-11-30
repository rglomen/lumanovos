/* =============================================================================
 *  X.509 v3 Sertifika Ayristirici, Kok CA Zincir Dogrulayicisi ve Imza Motoru
 *
 *  Desteklenen algoritmalar:
 *   - Ozetler     : SHA-256, SHA-384, SHA-512 (FIPS 180-4)
 *   - RSA         : 2048 / 3072 / 4096-bit PKCS#1 v1.5 ve RSASSA-PSS (MGF1)
 *   - Eliptik Egri: ECDSA NIST P-256 (secp256r1) ve NIST P-384 (secp384r1)
 *   - Kontroller  : SAN (dNSName + joker *.alan.com) / CN, gecerlilik tarihi
 *                   (UTCTime / GeneralizedTime), BasicConstraints (cA=TRUE),
 *                   `/etc/sertifikalar.lca` kok CA zinciri ve TLS 1.3
 *                   `CertificateVerify` el sikisma imzasi (RFC 8446 §4.4.3).
 * ============================================================================= */
#include "lum.h"
#include "tls.h"

/* ------------------------------------------------------------ SHA-384 / SHA-512 */
static const uint64_t K512[80] = {
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
    0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
    0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
    0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
    0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
    0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
    0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
    0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
    0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
    0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
    0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
    0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
    0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
    0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL,
};
#define ROR64(x, n) (((x) >> (n)) | ((x) << (64 - (n))))

struct sha512_st {
    uint64_t h[8];
    uint8_t  buf[128];
    uint64_t len;
};

static void sha512_block(uint64_t h[8], const uint8_t *p) {
    uint64_t w[80];
    for (int i = 0; i < 16; i++) {
        uint64_t v = 0;
        for (int b = 0; b < 8; b++) v = (v << 8) | p[i * 8 + b];
        w[i] = v;
    }
    for (int i = 16; i < 80; i++) {
        uint64_t s0 = ROR64(w[i - 15], 1) ^ ROR64(w[i - 15], 8) ^ (w[i - 15] >> 7);
        uint64_t s1 = ROR64(w[i - 2], 19) ^ ROR64(w[i - 2], 61) ^ (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint64_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 80; i++) {
        uint64_t s1 = ROR64(e, 14) ^ ROR64(e, 18) ^ ROR64(e, 41);
        uint64_t ch = (e & f) ^ (~e & g);
        uint64_t t1 = hh + s1 + ch + K512[i] + w[i];
        uint64_t s0 = ROR64(a, 28) ^ ROR64(a, 34) ^ ROR64(a, 39);
        uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint64_t t2 = s0 + maj;
        hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

static void sha512_run(const void *data, size_t len, uint8_t *out, bool is384) {
    static const uint64_t iv384[8] = {
        0xcbbb9d5dc1059ed8ULL, 0x629a292a367cd507ULL, 0x9159015a3070dd17ULL, 0x152fecd8f70e5939ULL,
        0x67332667ffc00b31ULL, 0x8eb44a8768581511ULL, 0xdb0c2e0d64f98fa7ULL, 0x47b5481dbefa4fa4ULL,
    };
    static const uint64_t iv512[8] = {
        0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
        0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL,
    };
    struct sha512_st c;
    memcpy(c.h, is384 ? iv384 : iv512, sizeof c.h);
    c.len = 0;
    const uint8_t *p = data;
    while (len) {
        size_t used = (size_t)(c.len % 128), take = 128 - used < len ? 128 - used : len;
        memcpy(c.buf + used, p, take);
        c.len += take; p += take; len -= take;
        if (c.len % 128 == 0) sha512_block(c.h, c.buf);
    }
    uint64_t bits = c.len * 8;
    size_t used = (size_t)(c.len % 128);
    c.buf[used++] = 0x80;
    if (used > 112) {
        memset(c.buf + used, 0, 128 - used);
        sha512_block(c.h, c.buf);
        used = 0;
    }
    memset(c.buf + used, 0, 120 - used);
    for (int i = 0; i < 8; i++) c.buf[120 + i] = (uint8_t)(bits >> (56 - 8 * i));
    sha512_block(c.h, c.buf);
    int words = is384 ? 6 : 8;
    for (int i = 0; i < words; i++)
        for (int b = 0; b < 8; b++)
            out[i * 8 + b] = (uint8_t)(c.h[i] >> (56 - 8 * b));
}

enum { HASH_SHA256 = 1, HASH_SHA384 = 2, HASH_SHA512 = 3 };

static int hash_compute(int alg, const void *data, size_t len, uint8_t out[64]) {
    if (alg == HASH_SHA256) {
        sha256_ctx c;
        sha256_init(&c);
        sha256_update(&c, data, len);
        sha256_final(&c, out);
        return 32;
    }
    if (alg == HASH_SHA384) { sha512_run(data, len, out, true);  return 48; }
    if (alg == HASH_SHA512) { sha512_run(data, len, out, false); return 64; }
    return -1;
}

/* ------------------------------------------------------------ Buyuk Tamsayi (4096-bit'e kadar) */
#define BN_WORDS 132

typedef struct {
    uint32_t d[BN_WORDS];   /* kucuk-endian uzuvlar: d[0] en dusuk 32-bit */
    int      n;             /* aktif uzuv sayisi */
} bn_t;

static void bn_trim(bn_t *a) {
    while (a->n > 0 && a->d[a->n - 1] == 0) a->n--;
}

static void bn_zero(bn_t *a) {
    memset(a, 0, sizeof *a);
}

static void bn_from_u32(bn_t *a, uint32_t v) {
    bn_zero(a);
    if (v) { a->d[0] = v; a->n = 1; }
}

static void bn_from_be(bn_t *a, const uint8_t *buf, size_t len) {
    bn_zero(a);
    while (len > 0 && *buf == 0) { buf++; len--; }
    if (len > BN_WORDS * 4) len = BN_WORDS * 4;
    for (size_t i = 0; i < len; i++) {
        uint8_t byte = buf[len - 1 - i];
        a->d[i >> 2] |= (uint32_t)byte << ((i & 3) * 8);
    }
    a->n = (int)((len + 3) >> 2);
    bn_trim(a);
}

static void bn_to_be(const bn_t *a, uint8_t *out, size_t out_len) {
    memset(out, 0, out_len);
    for (size_t i = 0; i < out_len; i++) {
        size_t wi = i >> 2;
        if (wi < (size_t)a->n)
            out[out_len - 1 - i] = (uint8_t)(a->d[wi] >> ((i & 3) * 8));
    }
}

static int bn_cmp(const bn_t *a, const bn_t *b) {
    if (a->n != b->n) return a->n < b->n ? -1 : 1;
    for (int i = a->n - 1; i >= 0; i--)
        if (a->d[i] != b->d[i]) return a->d[i] < b->d[i] ? -1 : 1;
    return 0;
}

static int bn_bitlen(const bn_t *a) {
    if (a->n == 0) return 0;
    uint32_t top = a->d[a->n - 1];
    int bits = (a->n - 1) * 32;
    while (top) { bits++; top >>= 1; }
    return bits;
}

static int bn_get_bit(const bn_t *a, int bit) {
    int w = bit >> 5;
    if (w >= a->n) return 0;
    return (a->d[w] >> (bit & 31)) & 1;
}

/* a >= b varsayilir */
static void bn_sub_raw(bn_t *r, const bn_t *a, const bn_t *b) {
    uint64_t borrow = 0;
    int n = a->n;
    for (int i = 0; i < n; i++) {
        uint64_t av = a->d[i];
        uint64_t bv = i < b->n ? b->d[i] : 0;
        uint64_t d = av - bv - borrow;
        r->d[i] = (uint32_t)d;
        borrow = (d >> 63) & 1;
    }
    for (int i = n; i < BN_WORDS; i++) r->d[i] = 0;
    r->n = n;
    bn_trim(r);
}

static void bn_addmod(bn_t *r, const bn_t *a, const bn_t *b, const bn_t *m) {
    uint64_t carry = 0;
    int n = a->n > b->n ? a->n : b->n;
    bn_t tmp;
    bn_zero(&tmp);
    for (int i = 0; i < n; i++) {
        uint64_t s = (uint64_t)(i < a->n ? a->d[i] : 0) + (i < b->n ? b->d[i] : 0) + carry;
        tmp.d[i] = (uint32_t)s;
        carry = s >> 32;
    }
    if (carry && n < BN_WORDS) tmp.d[n++] = (uint32_t)carry;
    tmp.n = n;
    bn_trim(&tmp);
    if (bn_cmp(&tmp, m) >= 0) bn_sub_raw(&tmp, &tmp, m);
    *r = tmp;
}

static void bn_submod(bn_t *r, const bn_t *a, const bn_t *b, const bn_t *m) {
    if (bn_cmp(a, b) >= 0) {
        bn_sub_raw(r, a, b);
    } else {
        bn_t diff;
        bn_sub_raw(&diff, b, a);
        bn_sub_raw(r, m, &diff);
    }
}

/* (a * b) mod m : 264-uzuv carpim + bolme kalani */
static void bn_mulmod(bn_t *r, const bn_t *a, const bn_t *b, const bn_t *m) {
    if (a->n == 0 || b->n == 0 || m->n == 0) { bn_zero(r); return; }
    uint32_t prod[BN_WORDS * 2];
    int pn = a->n + b->n;
    memset(prod, 0, (size_t)pn * sizeof(uint32_t));

    for (int i = 0; i < a->n; i++) {
        uint64_t av = a->d[i], carry = 0;
        for (int j = 0; j < b->n; j++) {
            uint64_t cur = prod[i + j] + av * b->d[j] + carry;
            prod[i + j] = (uint32_t)cur;
            carry = cur >> 32;
        }
        prod[i + b->n] = (uint32_t)carry;
    }
    while (pn > 0 && prod[pn - 1] == 0) pn--;

    int mbits = bn_bitlen(m);
    int pbits = pn > 0 ? (pn - 1) * 32 : 0;
    if (pn > 0) {
        uint32_t top = prod[pn - 1];
        while (top) { pbits++; top >>= 1; }
    }

    if (pbits < mbits) {
        bn_zero(r);
        for (int i = 0; i < pn && i < BN_WORDS; i++) r->d[i] = prod[i];
        r->n = pn < BN_WORDS ? pn : BN_WORDS;
        bn_trim(r);
        return;
    }

    /* Kelime kaydirmali hizli moduler indirgeme */
    int shift = pbits - mbits;
    uint32_t msh[BN_WORDS * 2];
    int mn = m->n;
    for (; shift >= 0; shift--) {
        int woff = shift >> 5;
        int boff = shift & 31;
        int top_w = woff + mn;
        /* prod >= (m << shift) mi? */
        uint32_t hi_m = boff ? (m->d[mn - 1] >> (32 - boff)) : 0;
        int m_top = hi_m ? top_w : top_w - 1;
        bool ge = false;
        if (pn - 1 > m_top) {
            ge = true;
        } else if (pn - 1 == m_top) {
            for (int k = m_top; k >= woff; k--) {
                int mi = k - woff;
                uint32_t mv = 0;
                if (mi < mn) mv |= m->d[mi] << boff;
                if (boff && mi > 0) mv |= m->d[mi - 1] >> (32 - boff);
                if (prod[k] != mv) { ge = prod[k] > mv; break; }
                if (k == woff) ge = true;
            }
        }
        if (ge) {
            uint64_t borrow = 0;
            for (int k = woff; k <= m_top; k++) {
                int mi = k - woff;
                uint32_t mv32 = 0;
                if (mi < mn) mv32 |= m->d[mi] << boff;
                if (boff && mi > 0) mv32 |= m->d[mi - 1] >> (32 - boff);
                uint64_t d = (uint64_t)prod[k] - (uint64_t)mv32 - borrow;
                prod[k] = (uint32_t)d;
                borrow = (d >> 63) & 1;
            }
            for (int k = m_top + 1; borrow && k < pn; k++) {
                uint64_t d = (uint64_t)prod[k] - borrow;
                prod[k] = (uint32_t)d;
                borrow = (d >> 63) & 1;
            }
            while (pn > 0 && prod[pn - 1] == 0) pn--;
        }
        (void)msh;
    }

    bn_zero(r);
    for (int i = 0; i < pn && i < BN_WORDS; i++) r->d[i] = prod[i];
    r->n = pn < BN_WORDS ? pn : BN_WORDS;
    bn_trim(r);
}

static void bn_modexp(bn_t *r, const bn_t *base, const bn_t *exp, const bn_t *mod) {
    bn_t acc, b = *base;
    if (bn_cmp(&b, mod) >= 0) {
        bn_t one; bn_from_u32(&one, 1);
        bn_mulmod(&b, &b, &one, mod);
    }
    bn_from_u32(&acc, 1);
    int bits = bn_bitlen(exp);
    for (int i = bits - 1; i >= 0; i--) {
        bn_mulmod(&acc, &acc, &acc, mod);
        if (bn_get_bit(exp, i))
            bn_mulmod(&acc, &acc, &b, mod);
    }
    *r = acc;
}

/* mod asal oldugunda Fermat: a^(mod - 2) mod m */
static void bn_modinv_prime(bn_t *r, const bn_t *a, const bn_t *p) {
    bn_t two, pm2;
    bn_from_u32(&two, 2);
    bn_sub_raw(&pm2, p, &two);
    bn_modexp(r, a, &pm2, p);
}

/* ------------------------------------------------------------ Eliptik Egri: P-256 & P-384 */
struct ec_curve_def {
    int            coord_len;
    const uint8_t *p;
    const uint8_t *n;
    const uint8_t *b;
    const uint8_t *gx;
    const uint8_t *gy;
};

static const uint8_t P256_P[32]  = {0xFF,0xFF,0xFF,0xFF,0x00,0x00,0x00,0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
                                    0x00,0x00,0x00,0x00,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
static const uint8_t P256_N[32]  = {0xFF,0xFF,0xFF,0xFF,0x00,0x00,0x00,0x00,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,
                                    0xBC,0xE6,0xFA,0xAD,0xA7,0x17,0x9E,0x84,0xF3,0xB9,0xCA,0xC2,0xFC,0x63,0x25,0x51};
static const uint8_t P256_B[32]  = {0x5A,0xC6,0x35,0xD8,0xAA,0x3A,0x93,0xE7,0xB3,0xEB,0xBD,0x55,0x76,0x98,0x86,0xBC,
                                    0x65,0x1D,0x06,0xB0,0xCC,0x53,0xB0,0xF6,0x3B,0xCE,0x3C,0x3E,0x27,0xD2,0x60,0x4B};
static const uint8_t P256_GX[32] = {0x6B,0x17,0xD1,0xF2,0xE1,0x2C,0x42,0x47,0xF8,0xBC,0xE6,0xE5,0x63,0xA4,0x40,0xF2,
                                    0x77,0x03,0x7D,0x81,0x2D,0xEB,0x33,0xA0,0xF4,0xA1,0x39,0x45,0xD8,0x98,0xC2,0x96};
static const uint8_t P256_GY[32] = {0x4F,0xE3,0x42,0xE2,0xFE,0x1A,0x7F,0x9B,0x8E,0xE7,0xEB,0x4A,0x7C,0x0F,0x9E,0x16,
                                    0x2B,0xCE,0x33,0x57,0x6B,0x31,0x5E,0xCE,0xCB,0xB6,0x40,0x68,0x37,0xBF,0x51,0xF5};

static const uint8_t P384_P[48]  = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,
                                    0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFE,
                                    0xFF,0xFF,0xFF,0xFF,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF,0xFF,0xFF,0xFF};
static const uint8_t P384_N[48]  = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,
                                    0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xC7,0x63,0x4D,0x81,0xF4,0x37,0x2D,0xDF,
                                    0x58,0x1A,0x0D,0xB2,0x48,0xB0,0xA7,0x7A,0xEC,0xEC,0x19,0x6A,0xCC,0xC5,0x29,0x73};
static const uint8_t P384_B[48]  = {0xB3,0x31,0x2F,0xA7,0xE2,0x3E,0xE7,0xE4,0x98,0x8E,0x05,0x6B,0xE3,0xF8,0x2D,0x19,
                                    0x18,0x1D,0x9C,0x6E,0xFE,0x81,0x41,0x12,0x03,0x14,0x08,0x8F,0x50,0x13,0x87,0x5A,
                                    0xC6,0x56,0x39,0x8D,0x8A,0x2E,0xD1,0x9D,0x2A,0x85,0xC8,0xED,0xD3,0xEC,0x2A,0xEF};
static const uint8_t P384_GX[48] = {0xAA,0x87,0xCA,0x22,0xBE,0x8B,0x05,0x37,0x8E,0xB1,0xC7,0x1E,0xF3,0x20,0xAD,0x74,
                                    0x6E,0x1D,0x3B,0x62,0x8B,0xA7,0x9B,0x98,0x59,0xF7,0x41,0xE0,0x82,0x54,0x2A,0x38,
                                    0x55,0x02,0xF2,0x5D,0xBF,0x55,0x29,0x6C,0x3A,0x54,0x5E,0x38,0x72,0x76,0x0A,0xB7};
static const uint8_t P384_GY[48] = {0x36,0x17,0xDE,0x4A,0x96,0x26,0x2C,0x6F,0x5D,0x9E,0x98,0xBF,0x92,0x92,0xDC,0x29,
                                    0xF8,0xF4,0x1D,0xBD,0x28,0x9A,0x14,0x7C,0xE9,0xDA,0x31,0x13,0xB5,0xF0,0xB8,0xC0,
                                    0x0A,0x60,0xB1,0xCE,0x1D,0x7E,0x81,0x9D,0x7A,0x43,0x1D,0x7C,0x90,0xEA,0x0E,0x5F};

static const struct ec_curve_def CURVE_P256 = {32, P256_P, P256_N, P256_B, P256_GX, P256_GY};
static const struct ec_curve_def CURVE_P384 = {48, P384_P, P384_N, P384_B, P384_GX, P384_GY};

typedef struct { bn_t x, y, z; } ec_pt;

static void ec_double(ec_pt *r, const ec_pt *pt, const bn_t *p) {
    if (pt->z.n == 0 || pt->y.n == 0) { bn_zero(&r->x); bn_zero(&r->y); bn_zero(&r->z); return; }
    bn_t z2, xmz2, xpz2, m, t, y2, s, x3, y4, y3, z3;
    bn_mulmod(&z2, &pt->z, &pt->z, p);
    bn_submod(&xmz2, &pt->x, &z2, p);
    bn_addmod(&xpz2, &pt->x, &z2, p);
    bn_mulmod(&t, &xmz2, &xpz2, p);
    bn_addmod(&m, &t, &t, p);
    bn_addmod(&m, &m, &t, p);               /* M = 3*(X - Z^2)*(X + Z^2) */

    bn_mulmod(&y2, &pt->y, &pt->y, p);
    bn_mulmod(&s, &pt->x, &y2, p);
    bn_addmod(&s, &s, &s, p);
    bn_addmod(&s, &s, &s, p);               /* S = 4*X*Y^2 */

    bn_mulmod(&x3, &m, &m, p);
    bn_submod(&x3, &x3, &s, p);
    bn_submod(&x3, &x3, &s, p);             /* X' = M^2 - 2*S */

    bn_mulmod(&y4, &y2, &y2, p);
    bn_addmod(&y4, &y4, &y4, p);
    bn_addmod(&y4, &y4, &y4, p);
    bn_addmod(&y4, &y4, &y4, p);            /* 8*Y^4 */

    bn_submod(&t, &s, &x3, p);
    bn_mulmod(&y3, &m, &t, p);
    bn_submod(&y3, &y3, &y4, p);            /* Y' = M*(S - X') - 8*Y^4 */

    bn_mulmod(&z3, &pt->y, &pt->z, p);
    bn_addmod(&z3, &z3, &z3, p);            /* Z' = 2*Y*Z */

    r->x = x3; r->y = y3; r->z = z3;
}

static void ec_add(ec_pt *r, const ec_pt *a, const ec_pt *b, const bn_t *p) {
    if (a->z.n == 0) { *r = *b; return; }
    if (b->z.n == 0) { *r = *a; return; }

    bn_t z1z1, z2z2, u1, u2, s1, s2, h, rr, hh, hhh, v, x3, y3, z3, t;
    bn_mulmod(&z1z1, &a->z, &a->z, p);
    bn_mulmod(&z2z2, &b->z, &b->z, p);
    bn_mulmod(&u1, &a->x, &z2z2, p);
    bn_mulmod(&u2, &b->x, &z1z1, p);
    bn_mulmod(&t, &b->z, &z2z2, p);
    bn_mulmod(&s1, &a->y, &t, p);
    bn_mulmod(&t, &a->z, &z1z1, p);
    bn_mulmod(&s2, &b->y, &t, p);

    if (bn_cmp(&u1, &u2) == 0) {
        if (bn_cmp(&s1, &s2) == 0) ec_double(r, a, p);
        else { bn_zero(&r->x); bn_zero(&r->y); bn_zero(&r->z); }
        return;
    }

    bn_submod(&h, &u2, &u1, p);
    bn_submod(&rr, &s2, &s1, p);
    bn_mulmod(&hh, &h, &h, p);
    bn_mulmod(&hhh, &hh, &h, p);
    bn_mulmod(&v, &u1, &hh, p);

    bn_mulmod(&x3, &rr, &rr, p);
    bn_submod(&x3, &x3, &hhh, p);
    bn_submod(&x3, &x3, &v, p);
    bn_submod(&x3, &x3, &v, p);

    bn_submod(&t, &v, &x3, p);
    bn_mulmod(&y3, &rr, &t, p);
    bn_mulmod(&t, &s1, &hhh, p);
    bn_submod(&y3, &y3, &t, p);

    bn_mulmod(&t, &a->z, &b->z, p);
    bn_mulmod(&z3, &t, &h, p);

    r->x = x3; r->y = y3; r->z = z3;
}

static bool ecdsa_verify_raw(const struct ec_curve_def *cv,
                             const uint8_t *qx_b, const uint8_t *qy_b,
                             const uint8_t *hash, size_t hlen,
                             const bn_t *sig_r, const bn_t *sig_s) {
    bn_t p, n, b, qx, qy, z, sinv, u1, u2;
    bn_from_be(&p, cv->p, (size_t)cv->coord_len);
    bn_from_be(&n, cv->n, (size_t)cv->coord_len);
    bn_from_be(&b, cv->b, (size_t)cv->coord_len);
    bn_from_be(&qx, qx_b, (size_t)cv->coord_len);
    bn_from_be(&qy, qy_b, (size_t)cv->coord_len);

    if (sig_r->n == 0 || sig_s->n == 0 || bn_cmp(sig_r, &n) >= 0 || bn_cmp(sig_s, &n) >= 0)
        return false;
    if (qx.n == 0 || qy.n == 0 || bn_cmp(&qx, &p) >= 0 || bn_cmp(&qy, &p) >= 0)
        return false;

    /* Q noktasinin egri uzerinde oldugunu dogrula: y^2 == x^3 - 3x + b (mod p) */
    bn_t lhs, rhs, t;
    bn_mulmod(&lhs, &qy, &qy, &p);
    bn_mulmod(&rhs, &qx, &qx, &p);
    bn_mulmod(&rhs, &rhs, &qx, &p);
    bn_addmod(&t, &qx, &qx, &p);
    bn_addmod(&t, &t, &qx, &p);
    bn_submod(&rhs, &rhs, &t, &p);
    bn_addmod(&rhs, &rhs, &b, &p);
    if (bn_cmp(&lhs, &rhs) != 0) return false;

    size_t zlen = hlen > (size_t)cv->coord_len ? (size_t)cv->coord_len : hlen;
    bn_from_be(&z, hash, zlen);
    if (bn_cmp(&z, &n) >= 0) bn_sub_raw(&z, &z, &n);

    bn_modinv_prime(&sinv, sig_s, &n);
    bn_mulmod(&u1, &z, &sinv, &n);
    bn_mulmod(&u2, sig_r, &sinv, &n);

    ec_pt G, Q, GQ, R;
    bn_from_be(&G.x, cv->gx, (size_t)cv->coord_len);
    bn_from_be(&G.y, cv->gy, (size_t)cv->coord_len);
    bn_from_u32(&G.z, 1);
    Q.x = qx; Q.y = qy; bn_from_u32(&Q.z, 1);
    ec_add(&GQ, &G, &Q, &p);

    bn_zero(&R.x); bn_zero(&R.y); bn_zero(&R.z);
    int max_b = cv->coord_len * 8;
    for (int i = max_b - 1; i >= 0; i--) {
        ec_double(&R, &R, &p);
        int b1 = bn_get_bit(&u1, i), b2 = bn_get_bit(&u2, i);
        if (b1 && b2) ec_add(&R, &R, &GQ, &p);
        else if (b1)  ec_add(&R, &R, &G, &p);
        else if (b2)  ec_add(&R, &R, &Q, &p);
    }
    if (R.z.n == 0) return false;

    bn_t z2, z2inv, rx, one;
    bn_mulmod(&z2, &R.z, &R.z, &p);
    bn_modinv_prime(&z2inv, &z2, &p);
    bn_mulmod(&rx, &R.x, &z2inv, &p);
    bn_from_u32(&one, 1);
    bn_mulmod(&rx, &rx, &one, &n);
    return bn_cmp(&rx, sig_r) == 0;
}

/* ------------------------------------------------------------ RSA PKCS#1 v1.5 ve RSASSA-PSS */
static void mgf1_xor(uint8_t *dst, size_t dlen, const uint8_t *seed, size_t slen, int halg) {
    uint8_t in[128], md[64];
    if (slen > 64) return;
    memcpy(in, seed, slen);
    uint32_t ctr = 0;
    size_t off = 0;
    while (off < dlen) {
        in[slen + 0] = (uint8_t)(ctr >> 24);
        in[slen + 1] = (uint8_t)(ctr >> 16);
        in[slen + 2] = (uint8_t)(ctr >> 8);
        in[slen + 3] = (uint8_t)ctr;
        int hlen = hash_compute(halg, in, slen + 4, md);
        if (hlen <= 0) return;
        for (int i = 0; i < hlen && off < dlen; i++, off++)
            dst[off] ^= md[i];
        ctr++;
    }
}

static bool rsa_verify_pkcs1(const uint8_t *mod_b, size_t mod_len,
                             const uint8_t *exp_b, size_t exp_len,
                             int halg, const uint8_t *hash, size_t hlen,
                             const uint8_t *sig, size_t sig_len) {
    if (mod_len < 128 || mod_len > 512 || sig_len != mod_len) return false;
    bn_t n, e, s, m;
    bn_from_be(&n, mod_b, mod_len);
    bn_from_be(&e, exp_b, exp_len);
    bn_from_be(&s, sig, sig_len);
    if (bn_cmp(&s, &n) >= 0) return false;
    bn_modexp(&m, &s, &e, &n);

    uint8_t em[512];
    bn_to_be(&m, em, mod_len);

    static const uint8_t di256[19] = {0x30,0x31,0x30,0x0d,0x06,0x09,0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x01,0x05,0x00,0x04,0x20};
    static const uint8_t di384[19] = {0x30,0x41,0x30,0x0d,0x06,0x09,0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x02,0x05,0x00,0x04,0x30};
    static const uint8_t di512[19] = {0x30,0x51,0x30,0x0d,0x06,0x09,0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x03,0x05,0x00,0x04,0x40};
    const uint8_t *di = halg == HASH_SHA256 ? di256 : halg == HASH_SHA384 ? di384 : di512;

    size_t tlen = 19 + hlen;
    if (mod_len < tlen + 11) return false;
    if (em[0] != 0x00 || em[1] != 0x01) return false;
    size_t ps_end = mod_len - tlen - 1;
    for (size_t i = 2; i < ps_end; i++)
        if (em[i] != 0xFF) return false;
    if (em[ps_end] != 0x00) return false;
    if (memcmp(em + ps_end + 1, di, 19) != 0) return false;
    return memcmp(em + ps_end + 20, hash, hlen) == 0;
}

static bool rsa_verify_pss(const uint8_t *mod_b, size_t mod_len,
                           const uint8_t *exp_b, size_t exp_len,
                           int halg, const uint8_t *hash, size_t hlen,
                           const uint8_t *sig, size_t sig_len) {
    if (mod_len < 128 || mod_len > 512 || sig_len != mod_len) return false;
    bn_t n, e, s, m;
    bn_from_be(&n, mod_b, mod_len);
    bn_from_be(&e, exp_b, exp_len);
    bn_from_be(&s, sig, sig_len);
    if (bn_cmp(&s, &n) >= 0) return false;
    bn_modexp(&m, &s, &e, &n);

    int em_bits = bn_bitlen(&n) - 1;
    size_t em_len = (size_t)((em_bits + 7) / 8);
    if (em_len > mod_len || em_len < hlen + 2) return false;

    uint8_t full[512];
    bn_to_be(&m, full, mod_len);
    uint8_t *em = full + (mod_len - em_len);
    if (em[em_len - 1] != 0xBC) return false;

    size_t db_len = em_len - hlen - 1;
    int top_zero = (int)(8 * em_len - (size_t)em_bits);
    uint8_t mask = (uint8_t)(0xFFu >> top_zero);
    if (em[0] & ~mask) return false;

    const uint8_t *H = em + db_len;
    mgf1_xor(em, db_len, H, hlen, halg);
    em[0] &= mask;

    size_t idx = 0;
    while (idx < db_len && em[idx] == 0x00) idx++;
    if (idx >= db_len || em[idx] != 0x01) return false;
    idx++;

    size_t salt_len = db_len - idx;
    if (salt_len > 256) return false;
    uint8_t mprime[8 + 64 + 256], hprime[64];
    memset(mprime, 0, 8);
    memcpy(mprime + 8, hash, hlen);
    if (salt_len) memcpy(mprime + 8 + hlen, em + idx, salt_len);
    if (hash_compute(halg, mprime, 8 + hlen + salt_len, hprime) != (int)hlen) return false;
    return memcmp(H, hprime, hlen) == 0;
}

/* ------------------------------------------------------------ ASN.1 DER ve X.509 Ayristirma */
static bool asn1_tlv(const uint8_t *buf, size_t len, size_t *off,
                     uint8_t *tag, const uint8_t **val, size_t *vlen,
                     const uint8_t **raw, size_t *rlen) {
    if (*off >= len) return false;
    size_t start = *off;
    uint8_t t = buf[(*off)++];
    if (*off >= len) return false;
    uint8_t b = buf[(*off)++];
    size_t l = 0;
    if (b < 0x80) {
        l = b;
    } else {
        size_t nb = b & 0x7F;
        if (nb == 0 || nb > 4 || *off + nb > len) return false;
        for (size_t i = 0; i < nb; i++) l = (l << 8) | buf[(*off)++];
    }
    if (*off + l > len) return false;
    if (tag)  *tag  = t;
    if (val)  *val  = buf + *off;
    if (vlen) *vlen = l;
    if (raw)  *raw  = buf + start;
    if (rlen) *rlen = (*off + l) - start;
    *off += l;
    return true;
}

enum { PK_NONE = 0, PK_RSA = 1, PK_EC256 = 2, PK_EC384 = 3 };
enum { SIG_RSA_SHA256 = 1, SIG_RSA_SHA384, SIG_RSA_SHA512, SIG_RSA_PSS,
       SIG_ECDSA_SHA256, SIG_ECDSA_SHA384, SIG_ECDSA_SHA512 };

struct x509_pubkey {
    int            type;
    const uint8_t *k1;
    size_t         k1_len;
    const uint8_t *k2;
    size_t         k2_len;
};

struct x509_cert {
    const uint8_t *tbs;
    size_t         tbs_len;
    const uint8_t *issuer_raw;
    size_t         issuer_len;
    const uint8_t *subj_raw;
    size_t         subj_len;
    uint64_t       not_before;
    uint64_t       not_after;
    struct x509_pubkey pub;
    int            sig_alg;
    int            pss_halg;
    const uint8_t *sig;
    size_t         sig_len;
    const uint8_t *san_val;
    size_t         san_len;
    char           cn[64];
    char           issuer_cn[64];
    bool           is_ca;
};

static const uint8_t OID_RSA_ENC[]    = {0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x01,0x01};
static const uint8_t OID_RSA_PSS[]    = {0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x01,0x0A};
static const uint8_t OID_RSA_S256[]   = {0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x01,0x0B};
static const uint8_t OID_RSA_S384[]   = {0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x01,0x0C};
static const uint8_t OID_RSA_S512[]   = {0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x01,0x0D};
static const uint8_t OID_EC_PUB[]     = {0x2A,0x86,0x48,0xCE,0x3D,0x02,0x01};
static const uint8_t OID_P256[]       = {0x2A,0x86,0x48,0xCE,0x3D,0x03,0x01,0x07};
static const uint8_t OID_P384[]       = {0x2B,0x81,0x04,0x00,0x22};
static const uint8_t OID_ECDSA_S256[] = {0x2A,0x86,0x48,0xCE,0x3D,0x04,0x03,0x02};
static const uint8_t OID_ECDSA_S384[] = {0x2A,0x86,0x48,0xCE,0x3D,0x04,0x03,0x03};
static const uint8_t OID_ECDSA_S512[] = {0x2A,0x86,0x48,0xCE,0x3D,0x04,0x03,0x04};
static const uint8_t OID_SHA384[]     = {0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x02};
static const uint8_t OID_SHA512[]     = {0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x03};
static const uint8_t OID_SAN[]        = {0x55,0x1D,0x11};
static const uint8_t OID_BC[]         = {0x55,0x1D,0x13};
static const uint8_t OID_AT_CN[]      = {0x55,0x04,0x03};
static const uint8_t OID_AT_ORG[]     = {0x55,0x04,0x0A};

#define OID_EQ(v, vl, c) ((vl) == sizeof(c) && memcmp((v), (c), sizeof(c)) == 0)

static int dec2(const uint8_t *p) {
    if (p[0] < '0' || p[0] > '9' || p[1] < '0' || p[1] > '9') return -1;
    return (p[0] - '0') * 10 + (p[1] - '0');
}

static bool parse_asn1_time(uint8_t tag, const uint8_t *v, size_t len, uint64_t *out) {
    int year, mon, day, hr, mn, sc = 0;
    size_t pos = 0;
    if (tag == 0x17) {          /* UTCTime: YYMMDDHHMM[SS]Z */
        if (len < 11) return false;
        int yy = dec2(v);
        if (yy < 0) return false;
        year = yy >= 50 ? 1900 + yy : 2000 + yy;
        pos = 2;
    } else if (tag == 0x18) {   /* GeneralizedTime: YYYYMMDDHHMM[SS]Z */
        if (len < 13) return false;
        int c1 = dec2(v), c2 = dec2(v + 2);
        if (c1 < 0 || c2 < 0) return false;
        year = c1 * 100 + c2;
        pos = 4;
    } else {
        return false;
    }
    mon = dec2(v + pos); day = dec2(v + pos + 2);
    hr  = dec2(v + pos + 4); mn = dec2(v + pos + 6);
    if (mon < 1 || mon > 12 || day < 1 || day > 31 || hr < 0 || hr > 23 || mn < 0 || mn > 59)
        return false;
    pos += 8;
    if (pos + 2 <= len && v[pos] >= '0' && v[pos] <= '9') {
        sc = dec2(v + pos);
        if (sc < 0 || sc > 60) return false;
    }
    static const int mdays[12] = {0,31,59,90,120,151,181,212,243,273,304,334};
    if (year < 1970) { *out = 0; return true; }
    int64_t y = year - 1970;
    int64_t leaps = (year - 1969) / 4 - (year - 1901) / 100 + (year - 1601) / 400;
    bool is_leap = (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
    int64_t days = y * 365 + leaps + mdays[mon - 1] + (day - 1) + (is_leap && mon > 2 ? 1 : 0);
    *out = (uint64_t)days * 86400ULL + (uint64_t)hr * 3600ULL + (uint64_t)mn * 60ULL + (uint64_t)sc;
    return true;
}

static void extract_cn(const uint8_t *dn_val, size_t dn_len, char *out, size_t max) {
    out[0] = 0;
    char org[64] = "";
    size_t off = 0;
    while (off < dn_len) {
        uint8_t rtag; const uint8_t *rval; size_t rlen;
        if (!asn1_tlv(dn_val, dn_len, &off, &rtag, &rval, &rlen, 0, 0) || rtag != 0x31) continue;
        size_t roff = 0;
        while (roff < rlen) {
            uint8_t stag; const uint8_t *aval; size_t alen;
            if (!asn1_tlv(rval, rlen, &roff, &stag, &aval, &alen, 0, 0) || stag != 0x30) continue;
            size_t aoff = 0;
            uint8_t otag, vtag; const uint8_t *oval, *sval; size_t olen, slen;
            if (!asn1_tlv(aval, alen, &aoff, &otag, &oval, &olen, 0, 0) || otag != 0x06) continue;
            if (!asn1_tlv(aval, alen, &aoff, &vtag, &sval, &slen, 0, 0)) continue;
            if (OID_EQ(oval, olen, OID_AT_CN) && slen > 0) {
                size_t cp = slen < max - 1 ? slen : max - 1;
                memcpy(out, sval, cp); out[cp] = 0;
            } else if (OID_EQ(oval, olen, OID_AT_ORG) && slen > 0 && !org[0]) {
                size_t cp = slen < sizeof(org) - 1 ? slen : sizeof(org) - 1;
                memcpy(org, sval, cp); org[cp] = 0;
            }
        }
    }
    if (!out[0] && org[0]) snprintf(out, max, "%s", org);
}

static int parse_sig_alg(const uint8_t *alg_val, size_t alg_len, int *pss_halg) {
    size_t off = 0;
    uint8_t otag; const uint8_t *oid; size_t olen;
    if (!asn1_tlv(alg_val, alg_len, &off, &otag, &oid, &olen, 0, 0) || otag != 0x06) return 0;
    if (OID_EQ(oid, olen, OID_RSA_S256))   return SIG_RSA_SHA256;
    if (OID_EQ(oid, olen, OID_RSA_S384))   return SIG_RSA_SHA384;
    if (OID_EQ(oid, olen, OID_RSA_S512))   return SIG_RSA_SHA512;
    if (OID_EQ(oid, olen, OID_ECDSA_S256)) return SIG_ECDSA_SHA256;
    if (OID_EQ(oid, olen, OID_ECDSA_S384)) return SIG_ECDSA_SHA384;
    if (OID_EQ(oid, olen, OID_ECDSA_S512)) return SIG_ECDSA_SHA512;
    if (OID_EQ(oid, olen, OID_RSA_PSS)) {
        *pss_halg = HASH_SHA256;
        if (off < alg_len) {
            uint8_t ptag; const uint8_t *pval; size_t plen;
            if (asn1_tlv(alg_val, alg_len, &off, &ptag, &pval, &plen, 0, 0) && ptag == 0x30) {
                for (size_t i = 0; i + sizeof(OID_SHA384) <= plen; i++) {
                    if (memcmp(pval + i, OID_SHA384, sizeof(OID_SHA384)) == 0) *pss_halg = HASH_SHA384;
                    if (memcmp(pval + i, OID_SHA512, sizeof(OID_SHA512)) == 0) *pss_halg = HASH_SHA512;
                }
            }
        }
        return SIG_RSA_PSS;
    }
    return 0;
}

static bool parse_spki(const uint8_t *spki_val, size_t spki_len, struct x509_pubkey *pub) {
    memset(pub, 0, sizeof *pub);
    size_t off = 0;
    uint8_t atag, btag;
    const uint8_t *aval, *bval;
    size_t alen, blen;
    if (!asn1_tlv(spki_val, spki_len, &off, &atag, &aval, &alen, 0, 0) || atag != 0x30) return false;
    if (!asn1_tlv(spki_val, spki_len, &off, &btag, &bval, &blen, 0, 0) || btag != 0x03 || blen < 2 || bval[0] != 0)
        return false;
    const uint8_t *bits = bval + 1;
    size_t bits_len = blen - 1;

    size_t aoff = 0;
    uint8_t otag; const uint8_t *oid; size_t olen;
    if (!asn1_tlv(aval, alen, &aoff, &otag, &oid, &olen, 0, 0) || otag != 0x06) return false;

    if (OID_EQ(oid, olen, OID_RSA_ENC)) {
        size_t roff = 0;
        uint8_t rtag, ntag, etag;
        const uint8_t *rval, *nval, *eval;
        size_t rlen, nlen, elen;
        if (!asn1_tlv(bits, bits_len, &roff, &rtag, &rval, &rlen, 0, 0) || rtag != 0x30) return false;
        size_t ioff = 0;
        if (!asn1_tlv(rval, rlen, &ioff, &ntag, &nval, &nlen, 0, 0) || ntag != 0x02) return false;
        if (!asn1_tlv(rval, rlen, &ioff, &etag, &eval, &elen, 0, 0) || etag != 0x02) return false;
        while (nlen > 1 && *nval == 0) { nval++; nlen--; }
        while (elen > 1 && *eval == 0) { eval++; elen--; }
        pub->type = PK_RSA;
        pub->k1 = nval; pub->k1_len = nlen;
        pub->k2 = eval; pub->k2_len = elen;
        return true;
    }

    if (OID_EQ(oid, olen, OID_EC_PUB) && aoff < alen) {
        uint8_t ctag; const uint8_t *coid; size_t clen;
        if (!asn1_tlv(aval, alen, &aoff, &ctag, &coid, &clen, 0, 0) || ctag != 0x06) return false;
        if (OID_EQ(coid, clen, OID_P256) && bits_len == 65 && bits[0] == 0x04) {
            pub->type = PK_EC256;
            pub->k1 = bits + 1;  pub->k1_len = 32;
            pub->k2 = bits + 33; pub->k2_len = 32;
            return true;
        }
        if (OID_EQ(coid, clen, OID_P384) && bits_len == 97 && bits[0] == 0x04) {
            pub->type = PK_EC384;
            pub->k1 = bits + 1;  pub->k1_len = 48;
            pub->k2 = bits + 49; pub->k2_len = 48;
            return true;
        }
    }
    return false;
}

static bool parse_x509(const uint8_t *der, size_t der_len, struct x509_cert *out) {
    memset(out, 0, sizeof *out);
    size_t off = 0;
    uint8_t ctag; const uint8_t *cval; size_t clen;
    if (!asn1_tlv(der, der_len, &off, &ctag, &cval, &clen, 0, 0) || ctag != 0x30) return false;

    size_t coff = 0;
    uint8_t ttag, satag, sigtag;
    const uint8_t *tval, *saval, *sigval;
    size_t tlen, salen, siglen;
    if (!asn1_tlv(cval, clen, &coff, &ttag, &tval, &tlen, &out->tbs, &out->tbs_len) || ttag != 0x30) return false;
    if (!asn1_tlv(cval, clen, &coff, &satag, &saval, &salen, 0, 0) || satag != 0x30) return false;
    if (!asn1_tlv(cval, clen, &coff, &sigtag, &sigval, &siglen, 0, 0) || sigtag != 0x03 || siglen < 2 || sigval[0] != 0)
        return false;

    out->sig_alg = parse_sig_alg(saval, salen, &out->pss_halg);
    out->sig     = sigval + 1;
    out->sig_len = siglen - 1;

    size_t toff = 0;
    if (toff < tlen && tval[toff] == 0xA0) {
        if (!asn1_tlv(tval, tlen, &toff, 0, 0, 0, 0, 0)) return false;
    }
    /* serial + tbs signature alg */
    if (!asn1_tlv(tval, tlen, &toff, 0, 0, 0, 0, 0)) return false;
    if (!asn1_tlv(tval, tlen, &toff, 0, 0, 0, 0, 0)) return false;

    /* issuer */
    uint8_t itag; const uint8_t *ival; size_t ilen;
    if (!asn1_tlv(tval, tlen, &toff, &itag, &ival, &ilen, &out->issuer_raw, &out->issuer_len) || itag != 0x30)
        return false;
    extract_cn(ival, ilen, out->issuer_cn, sizeof out->issuer_cn);

    /* validity */
    uint8_t vtag; const uint8_t *vval; size_t vlen;
    if (!asn1_tlv(tval, tlen, &toff, &vtag, &vval, &vlen, 0, 0) || vtag != 0x30) return false;
    size_t voff = 0;
    uint8_t nb_t, na_t; const uint8_t *nb_v, *na_v; size_t nb_l, na_l;
    if (!asn1_tlv(vval, vlen, &voff, &nb_t, &nb_v, &nb_l, 0, 0)) return false;
    if (!asn1_tlv(vval, vlen, &voff, &na_t, &na_v, &na_l, 0, 0)) return false;
    if (!parse_asn1_time(nb_t, nb_v, nb_l, &out->not_before)) return false;
    if (!parse_asn1_time(na_t, na_v, na_l, &out->not_after)) return false;

    /* subject */
    uint8_t stag; const uint8_t *sval; size_t slen;
    if (!asn1_tlv(tval, tlen, &toff, &stag, &sval, &slen, &out->subj_raw, &out->subj_len) || stag != 0x30)
        return false;
    extract_cn(sval, slen, out->cn, sizeof out->cn);

    /* subjectPublicKeyInfo */
    uint8_t pktag; const uint8_t *pkval; size_t pklen;
    if (!asn1_tlv(tval, tlen, &toff, &pktag, &pkval, &pklen, 0, 0) || pktag != 0x30) return false;
    if (!parse_spki(pkval, pklen, &out->pub)) return false;

    /* uzantilar ([3] EXPLICIT SEQUENCE OF Extension) */
    while (toff < tlen) {
        uint8_t etag; const uint8_t *eval; size_t elen;
        if (!asn1_tlv(tval, tlen, &toff, &etag, &eval, &elen, 0, 0)) break;
        if (etag != 0xA3) continue;
        size_t eoff = 0;
        uint8_t seqt; const uint8_t *seqv; size_t seql;
        if (!asn1_tlv(eval, elen, &eoff, &seqt, &seqv, &seql, 0, 0) || seqt != 0x30) break;
        size_t xoff = 0;
        while (xoff < seql) {
            uint8_t xt; const uint8_t *xv; size_t xl;
            if (!asn1_tlv(seqv, seql, &xoff, &xt, &xv, &xl, 0, 0) || xt != 0x30) continue;
            size_t ioff = 0;
            uint8_t ot; const uint8_t *ov; size_t ol;
            if (!asn1_tlv(xv, xl, &ioff, &ot, &ov, &ol, 0, 0) || ot != 0x06) continue;
            uint8_t nt; const uint8_t *nv; size_t nl;
            if (!asn1_tlv(xv, xl, &ioff, &nt, &nv, &nl, 0, 0)) continue;
            if (nt == 0x01) {   /* critical BOOLEAN */
                if (!asn1_tlv(xv, xl, &ioff, &nt, &nv, &nl, 0, 0)) continue;
            }
            if (nt != 0x04) continue;
            if (OID_EQ(ov, ol, OID_SAN)) {
                out->san_val = nv;
                out->san_len = nl;
            } else if (OID_EQ(ov, ol, OID_BC)) {
                size_t boff = 0;
                uint8_t bseq; const uint8_t *bv; size_t bl;
                if (asn1_tlv(nv, nl, &boff, &bseq, &bv, &bl, 0, 0) && bseq == 0x30 && bl >= 3) {
                    size_t bi = 0;
                    uint8_t bt; const uint8_t *bval; size_t blen;
                    if (asn1_tlv(bv, bl, &bi, &bt, &bval, &blen, 0, 0) && bt == 0x01 && blen == 1 && bval[0] != 0)
                        out->is_ca = true;
                }
            }
        }
    }
    return true;
}

static bool parse_ecdsa_der_sig(const uint8_t *sig, size_t sig_len, bn_t *r, bn_t *s) {
    size_t off = 0;
    uint8_t stag, rtag, s2tag;
    const uint8_t *sval, *rval, *s2val;
    size_t slen, rlen, s2len;
    if (!asn1_tlv(sig, sig_len, &off, &stag, &sval, &slen, 0, 0) || stag != 0x30) return false;
    size_t ioff = 0;
    if (!asn1_tlv(sval, slen, &ioff, &rtag, &rval, &rlen, 0, 0) || rtag != 0x02) return false;
    if (!asn1_tlv(sval, slen, &ioff, &s2tag, &s2val, &s2len, 0, 0) || s2tag != 0x02) return false;
    while (rlen > 1 && *rval == 0) { rval++; rlen--; }
    while (s2len > 1 && *s2val == 0) { s2val++; s2len--; }
    bn_from_be(r, rval, rlen);
    bn_from_be(s, s2val, s2len);
    return true;
}

static bool verify_data_sig(const struct x509_pubkey *pub, int sig_alg, int pss_halg,
                            const uint8_t *msg, size_t msg_len,
                            const uint8_t *sig, size_t sig_len) {
    uint8_t h[64];
    int halg = 0;
    if (sig_alg == SIG_RSA_SHA256 || sig_alg == SIG_ECDSA_SHA256) halg = HASH_SHA256;
    else if (sig_alg == SIG_RSA_SHA384 || sig_alg == SIG_ECDSA_SHA384) halg = HASH_SHA384;
    else if (sig_alg == SIG_RSA_SHA512 || sig_alg == SIG_ECDSA_SHA512) halg = HASH_SHA512;
    else if (sig_alg == SIG_RSA_PSS) halg = pss_halg ? pss_halg : HASH_SHA256;
    else return false;

    int hlen = hash_compute(halg, msg, msg_len, h);
    if (hlen <= 0) return false;

    if (sig_alg == SIG_RSA_SHA256 || sig_alg == SIG_RSA_SHA384 || sig_alg == SIG_RSA_SHA512) {
        if (pub->type != PK_RSA) return false;
        return rsa_verify_pkcs1(pub->k1, pub->k1_len, pub->k2, pub->k2_len, halg, h, (size_t)hlen, sig, sig_len);
    }
    if (sig_alg == SIG_RSA_PSS) {
        if (pub->type != PK_RSA) return false;
        return rsa_verify_pss(pub->k1, pub->k1_len, pub->k2, pub->k2_len, halg, h, (size_t)hlen, sig, sig_len);
    }
    if (sig_alg == SIG_ECDSA_SHA256 || sig_alg == SIG_ECDSA_SHA384 || sig_alg == SIG_ECDSA_SHA512) {
        bn_t r, s;
        if (!parse_ecdsa_der_sig(sig, sig_len, &r, &s)) return false;
        if (pub->type == PK_EC256) return ecdsa_verify_raw(&CURVE_P256, pub->k1, pub->k2, h, (size_t)hlen, &r, &s);
        if (pub->type == PK_EC384) return ecdsa_verify_raw(&CURVE_P384, pub->k1, pub->k2, h, (size_t)hlen, &r, &s);
    }
    return false;
}

/* ------------------------------------------------------------ Alan Adi (SAN / Joker) Kontrolu */
static int ch_lo(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

static bool eq_ci(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (ch_lo((unsigned char)a[i]) != ch_lo((unsigned char)b[i])) return false;
    return true;
}

static bool dns_match(const char *pat, size_t plen, const char *host, size_t hlen) {
    if (plen == 0 || hlen == 0) return false;
    if (plen > 2 && pat[0] == '*' && pat[1] == '.') {
        const char *suffix = pat + 1;           /* ".example.com" */
        size_t slen = plen - 1;
        /* En az iki nokta icermeli (*.com reddedilir) ve yalnizca tek sol etiketi kapsar */
        size_t dots = 0;
        for (size_t i = 1; i < slen; i++) if (suffix[i] == '.') dots++;
        if (dots == 0 || hlen <= slen) return false;
        size_t prefix_len = hlen - slen;
        for (size_t i = 0; i < prefix_len; i++)
            if (host[i] == '.') return false;   /* alt-alt alan adini eslestirme */
        return eq_ci(suffix, host + prefix_len, slen);
    }
    return plen == hlen && eq_ci(pat, host, hlen);
}

static bool verify_hostname(const struct x509_cert *leaf, const char *host) {
    size_t hlen = strlen(host);
    if (hlen == 0) return false;
    bool saw_dns_san = false;

    if (leaf->san_val && leaf->san_len > 0) {
        size_t off = 0;
        uint8_t stag; const uint8_t *sval; size_t slen;
        if (asn1_tlv(leaf->san_val, leaf->san_len, &off, &stag, &sval, &slen, 0, 0) && stag == 0x30) {
            size_t ioff = 0;
            while (ioff < slen) {
                uint8_t gtag; const uint8_t *gval; size_t glen;
                if (!asn1_tlv(sval, slen, &ioff, &gtag, &gval, &glen, 0, 0)) break;
                if (gtag == 0x82) {             /* dNSName */
                    saw_dns_san = true;
                    if (dns_match((const char *)gval, glen, host, hlen)) return true;
                } else if (gtag == 0x87 && glen == 4) { /* iPAddress (IPv4) */
                    char ipstr[20];
                    snprintf(ipstr, sizeof ipstr, "%u.%u.%u.%u", gval[0], gval[1], gval[2], gval[3]);
                    if (strcmp(ipstr, host) == 0) return true;
                }
            }
        }
    }
    if (!saw_dns_san && leaf->cn[0])
        return dns_match(leaf->cn, strlen(leaf->cn), host, hlen);
    return false;
}

/* ------------------------------------------------------------ Kok CA Deposu (`/etc/sertifikalar.lca`) */
static uint8_t *g_ca_blob;
static size_t   g_ca_size;

static bool load_ca_store(void) {
    if (g_ca_blob) return true;
    struct lum_stat st;
    if (stat("/etc/sertifikalar.lca", &st) < 0 || st.size < 16 || st.size > 512 * 1024) return false;
    int fd = open("/etc/sertifikalar.lca", O_RDONLY);
    if (fd < 0) return false;
    uint8_t *buf = malloc((size_t)st.size);
    if (!buf) { close(fd); return false; }
    size_t got = 0;
    while (got < st.size) {
        long r = read(fd, buf + got, (size_t)st.size - got);
        if (r <= 0) break;
        got += (size_t)r;
    }
    close(fd);
    if (got != st.size || memcmp(buf, "LCA1", 4) != 0) { free(buf); return false; }
    g_ca_blob = buf;
    g_ca_size = got;
    return true;
}

/* `cert`'in bir kok CA tarafindan imzalandigini veya bizzat o kok CA oldugunu kontrol eder */
static bool match_trusted_root(const struct x509_cert *cert, char *ca_name, size_t ca_max) {
    if (!load_ca_store()) return false;
    uint32_t count = *(const uint32_t *)(g_ca_blob + 4);
    size_t off = 16;
    for (uint32_t i = 0; i < count && off + 8 <= g_ca_size; i++) {
        uint16_t subj_len = *(const uint16_t *)(g_ca_blob + off + 0);
        uint8_t  ktype    = g_ca_blob[off + 2];
        uint8_t  cn_len   = g_ca_blob[off + 3];
        uint16_t k1_len   = *(const uint16_t *)(g_ca_blob + off + 4);
        uint16_t k2_len   = *(const uint16_t *)(g_ca_blob + off + 6);
        off += 8;
        if (off + subj_len + cn_len + k1_len + k2_len > g_ca_size) break;

        const uint8_t *r_subj = g_ca_blob + off; off += subj_len;
        const uint8_t *r_cn   = g_ca_blob + off; off += cn_len;
        const uint8_t *r_k1   = g_ca_blob + off; off += k1_len;
        const uint8_t *r_k2   = g_ca_blob + off; off += k2_len;

        struct x509_pubkey rpub = { ktype, r_k1, k1_len, r_k2, k2_len };

        /* Dogrudan kok eslesmesi (sunucu zincirin tepesine koku koyduysa) */
        if (cert->subj_len == subj_len && memcmp(cert->subj_raw, r_subj, subj_len) == 0 &&
            cert->pub.type == rpub.type && cert->pub.k1_len == rpub.k1_len &&
            memcmp(cert->pub.k1, rpub.k1, rpub.k1_len) == 0) {
            if (ca_name && ca_max) {
                size_t cp = cn_len < ca_max - 1 ? cn_len : ca_max - 1;
                memcpy(ca_name, r_cn, cp); ca_name[cp] = 0;
            }
            return true;
        }

        /* Kok tarafindan imzalanmis ara veya yaprak sertifika */
        if (cert->issuer_len == subj_len && memcmp(cert->issuer_raw, r_subj, subj_len) == 0) {
            if (verify_data_sig(&rpub, cert->sig_alg, cert->pss_halg,
                                cert->tbs, cert->tbs_len, cert->sig, cert->sig_len)) {
                if (ca_name && ca_max) {
                    size_t cp = cn_len < ca_max - 1 ? cn_len : ca_max - 1;
                    memcpy(ca_name, r_cn, cp); ca_name[cp] = 0;
                }
                return true;
            }
        }
    }
    return false;
}

/* ------------------------------------------------------------ TLS 1.3 Zincir ve CertificateVerify API */
int tls_x509_verify_chain(const uint8_t *cert_msg, size_t msg_len,
                          const char *host, uint64_t now_unix,
                          struct tls_cert_ctx *ctx_out, char *err, int errlen) {
    memset(ctx_out, 0, sizeof *ctx_out);
    if (msg_len < 4) { snprintf(err, (size_t)errlen, "bozuk Certificate mesaji"); return -1; }

    size_t off = 0;
    uint8_t req_ctx_len = cert_msg[off++];
    if (off + req_ctx_len + 3 > msg_len) { snprintf(err, (size_t)errlen, "bozuk Certificate basligi"); return -1; }
    off += req_ctx_len;
    size_t list_len = ((size_t)cert_msg[off] << 16) | ((size_t)cert_msg[off + 1] << 8) | cert_msg[off + 2];
    off += 3;
    if (list_len == 0 || off + list_len > msg_len) { snprintf(err, (size_t)errlen, "sunucu sertifika gondermedi"); return -1; }

    struct x509_cert certs[8];
    int ncerts = 0;
    size_t list_end = off + list_len;
    while (off < list_end && ncerts < 8) {
        if (off + 3 > list_end) break;
        size_t clen = ((size_t)cert_msg[off] << 16) | ((size_t)cert_msg[off + 1] << 8) | cert_msg[off + 2];
        off += 3;
        if (clen == 0 || off + clen + 2 > list_end) { snprintf(err, (size_t)errlen, "kesik X.509 sertifikasi"); return -1; }
        if (!parse_x509(cert_msg + off, clen, &certs[ncerts])) {
            if (ncerts == 0) { snprintf(err, (size_t)errlen, "yaprak sertifika cozumlenemedi"); return -1; }
        } else {
            ncerts++;
        }
        off += clen;
        size_t ext_len = ((size_t)cert_msg[off] << 8) | cert_msg[off + 1];
        off += 2 + ext_len;
    }
    if (ncerts == 0) { snprintf(err, (size_t)errlen, "gecerli sertifika bulunamadi"); return -1; }

    /* 1. Alan adi (SAN / CN) dogrulamasi */
    if (!verify_hostname(&certs[0], host)) {
        snprintf(err, (size_t)errlen, "sertifika alan adi uyusmuyor (%s)", certs[0].cn[0] ? certs[0].cn : host);
        return -1;
    }

    /* 2. Tarih gecerliligi (RTC saati makulse: > 2023-11-14) */
    if (now_unix > 1700000000ULL) {
        for (int i = 0; i < ncerts; i++) {
            if (now_unix < certs[i].not_before) {
                snprintf(err, (size_t)errlen, "sertifika henuz gecerli degil");
                return -1;
            }
            if (now_unix > certs[i].not_after) {
                snprintf(err, (size_t)errlen, "sertifikanin suresi dolmus");
                return -1;
            }
        }
    }

    /* 3. Kok CA deposuna (/etc/sertifikalar.lca) kadar kriptografik imza zinciri */
    if (!load_ca_store()) {
        snprintf(err, (size_t)errlen, "kok sertifika deposu (/etc/sertifikalar.lca) bulunamadi");
        return -1;
    }

    int cur = 0;
    bool trusted = false;
    char root_label[64] = "";
    for (int depth = 0; depth < 8; depth++) {
        if (match_trusted_root(&certs[cur], root_label, sizeof root_label)) {
            trusted = true;
            break;
        }
        int next = -1;
        for (int j = 0; j < ncerts; j++) {
            if (j == cur) continue;
            if (!certs[j].is_ca) continue;
            if (certs[j].subj_len == certs[cur].issuer_len &&
                memcmp(certs[j].subj_raw, certs[cur].issuer_raw, certs[cur].issuer_len) == 0) {
                if (verify_data_sig(&certs[j].pub, certs[cur].sig_alg, certs[cur].pss_halg,
                                    certs[cur].tbs, certs[cur].tbs_len,
                                    certs[cur].sig, certs[cur].sig_len)) {
                    next = j;
                    break;
                }
            }
        }
        if (next < 0) break;
        cur = next;
    }

    if (!trusted) {
        snprintf(err, (size_t)errlen, "guvenilmeyen sertifika makami (%s)",
                 certs[0].issuer_cn[0] ? certs[0].issuer_cn : "bilinmeyen CA");
        return -1;
    }

    /* Yaprak acik anahtarini CertificateVerify adimi icin kopyala */
    if (certs[0].pub.k1_len > sizeof(ctx_out->k1) || certs[0].pub.k2_len > sizeof(ctx_out->k2)) {
        snprintf(err, (size_t)errlen, "desteklenmeyen anahtar boyutu");
        return -1;
    }
    ctx_out->key_type = certs[0].pub.type;
    ctx_out->k1_len   = (uint16_t)certs[0].pub.k1_len;
    ctx_out->k2_len   = (uint16_t)certs[0].pub.k2_len;
    memcpy(ctx_out->k1, certs[0].pub.k1, certs[0].pub.k1_len);
    memcpy(ctx_out->k2, certs[0].pub.k2, certs[0].pub.k2_len);
    snprintf(ctx_out->issuer, sizeof ctx_out->issuer, "%s",
             certs[0].issuer_cn[0] ? certs[0].issuer_cn : root_label);
    snprintf(ctx_out->root_ca, sizeof ctx_out->root_ca, "%s", root_label);
    return 0;
}

int tls_x509_verify_cv(const struct tls_cert_ctx *ctx,
                       const uint8_t transcript_hash[32],
                       const uint8_t *cv_msg, size_t cv_len,
                       char *err, int errlen) {
    if (cv_len < 4) { snprintf(err, (size_t)errlen, "bozuk CertificateVerify"); return -1; }
    uint16_t scheme = ((uint16_t)cv_msg[0] << 8) | cv_msg[1];
    size_t sig_len  = ((size_t)cv_msg[2] << 8) | cv_msg[3];
    if (4 + sig_len > cv_len) { snprintf(err, (size_t)errlen, "kesik CertificateVerify imzasi"); return -1; }

    int sig_alg = 0, pss_halg = 0;
    switch (scheme) {
    case 0x0403: sig_alg = SIG_ECDSA_SHA256; break;
    case 0x0503: sig_alg = SIG_ECDSA_SHA384; break;
    case 0x0603: sig_alg = SIG_ECDSA_SHA512; break;
    case 0x0804: sig_alg = SIG_RSA_PSS; pss_halg = HASH_SHA256; break;
    case 0x0805: sig_alg = SIG_RSA_PSS; pss_halg = HASH_SHA384; break;
    case 0x0806: sig_alg = SIG_RSA_PSS; pss_halg = HASH_SHA512; break;
    case 0x0401: sig_alg = SIG_RSA_SHA256; break;
    case 0x0501: sig_alg = SIG_RSA_SHA384; break;
    default:
        snprintf(err, (size_t)errlen, "desteklenmeyen imza semasi (0x%04x)", scheme);
        return -1;
    }

    /* RFC 8446 §4.4.3: 64x 0x20 + "TLS 1.3, server CertificateVerify" + 0x00 + Hash(Transcript) */
    static const char label[] = "TLS 1.3, server CertificateVerify";
    uint8_t content[64 + 33 + 1 + 32];
    memset(content, 0x20, 64);
    memcpy(content + 64, label, 33);
    content[97] = 0x00;
    memcpy(content + 98, transcript_hash, 32);

    struct x509_pubkey pub = { ctx->key_type, ctx->k1, ctx->k1_len, ctx->k2, ctx->k2_len };
    if (!verify_data_sig(&pub, sig_alg, pss_halg, content, sizeof content, cv_msg + 4, sig_len)) {
        snprintf(err, (size_t)errlen, "CertificateVerify el sikisma imzasi gecersiz");
        return -1;
    }
    return 0;
}
