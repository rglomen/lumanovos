/* TLS 1.3 istemcisi + X.509 Kok CA dogrulamasi + HTTP(S) istemcisi (libc).
 *
 *  TLS: X25519 anahtar degisimi, TLS_AES_128_GCM_SHA256 ve
 *       TLS_CHACHA20_POLY1305_SHA256, SNI, ALPN http/1.1.
 *  X.509: `/etc/sertifikalar.lca` Kok CA deposu uzerinden RSA (2048..4096,
 *         PKCS#1 v1.5 ve RSASSA-PSS) + ECDSA (P-256, P-384) imza zinciri,
 *         SAN/CN alan adi, gecerlilik suresi ve TLS 1.3 CertificateVerify kaniti. */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

/* ---- kriptografi */
typedef struct { uint32_t h[8]; uint8_t buf[64]; uint64_t len; } sha256_ctx;
void sha256_init(sha256_ctx *c);
void sha256_update(sha256_ctx *c, const void *data, size_t len);
void sha256_final(const sha256_ctx *c, uint8_t out[32]);       /* c degismez (ozet anlik goruntusu) */
void hmac_sha256(const uint8_t *key, size_t klen, const void *msg, size_t mlen, uint8_t out[32]);
void x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32]);
void x25519_base(uint8_t out[32], const uint8_t scalar[32]);

/* ---- X.509 sertifika dogrulama baglami */
struct tls_cert_ctx {
    int      key_type;
    uint16_t k1_len, k2_len;
    uint8_t  k1[512];
    uint8_t  k2[64];
    char     issuer[64];
    char     root_ca[64];
};
int tls_x509_verify_chain(const uint8_t *cert_msg, size_t msg_len,
                          const char *host, uint64_t now_unix,
                          struct tls_cert_ctx *ctx_out, char *err, int errlen);
int tls_x509_verify_cv(const struct tls_cert_ctx *ctx,
                       const uint8_t transcript_hash[32],
                       const uint8_t *cv_msg, size_t cv_len,
                       char *err, int errlen);

/* ---- TLS */
typedef struct tls tls_t;
tls_t *tls_connect(int sock, const char *host, char *err, int errlen);
tls_t *tls_connect_ex(int sock, const char *host, bool verify, char *err, int errlen);
long   tls_write(tls_t *t, const void *buf, long n);
long   tls_read(tls_t *t, void *buf, long n);                  /* 0 = baglanti kapandi */
void   tls_close(tls_t *t);
const char *tls_cipher_name(tls_t *t);
const char *tls_cert_issuer(tls_t *t);
const char *tls_cert_root(tls_t *t);
bool        tls_is_verified(tls_t *t);

/* ---- HTTP(S) istemcisi */
struct http_resp {
    int   status;               /* 200, 404 ... (<0: hata kodu) */
    char *body;                 /* malloc'lu govde (sonunda '\0'); http_free ile birak */
    long  len;
    char  type[64];             /* Content-Type */
    char  url[1024];            /* yonlendirmeler sonrasi son adres */
    char  err[96];              /* hata aciklamasi (Turkce) */
    bool  secure;               /* https uzerinden geldi */
    bool  verified;             /* X.509 Kok CA zinciri dogrulandi */
    char  cipher[40];
    char  issuer[64];
    char  root_ca[64];
    char  disp[128];            /* Content-Disposition (indirme adi) */
};
/* progress: (alinan, toplam veya -1, ctx) - indirme cubugu icin, 0 olabilir */
int  http_get(const char *url, struct http_resp *r, long maxbytes,
              void (*progress)(long got, long total, void *ctx), void *ctx);
int  http_get_insecure(const char *url, struct http_resp *r, long maxbytes,
                       void (*progress)(long got, long total, void *ctx), void *ctx);
/* method "GET"/"POST"; body icin ctype (0 = form-urlencoded) */
int  http_request(const char *method, const char *url, const char *body, long blen, const char *ctype,
                  struct http_resp *r, long maxbytes, void (*progress)(long got, long total, void *ctx), void *ctx);
void http_free(struct http_resp *r);
/* cerezler (bellekte; tarayici surecine ozel) */
void http_set_cookies(bool on);
void http_clear_cookies(void);
int  http_cookie_count(void);
void http_cookie_get(const char *url, char *out, int max);
void http_cookie_set(const char *url, const char *setcookie);
