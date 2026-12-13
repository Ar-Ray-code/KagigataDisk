#include "crypto.h"

#include <string.h>

#include "mbedtls/aes.h"
#include "mbedtls/constant_time.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/ecdsa.h"
#include "mbedtls/ecp.h"
#include "mbedtls/md.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/sha256.h"
#include "mbedtls/sha512.h"
#include "trng.h"

static mbedtls_ctr_drbg_context drbg;
static mbedtls_ecp_group p256;
static bool rng_ok;

static int entropy(void *ctx, unsigned char *out, size_t len) {
  (void)ctx;
  return trng_read(out, len) ? 0 : MBEDTLS_ERR_CTR_DRBG_ENTROPY_SOURCE_FAILED;
}

static int rng(void *ctx, unsigned char *out, size_t len) {
  (void)ctx;
  int r = mbedtls_ctr_drbg_random(&drbg, out, len);
  if (r) rng_ok = false;
  return r;
}

void crypto_init(void) {
  trng_init();
  uint8_t id[16];
  size_t id_len = trng_personalization(id, sizeof(id));
  mbedtls_ctr_drbg_init(&drbg);
  // CTR-DRBG with its derivation function conditions the raw TRNG bits.
  rng_ok = mbedtls_ctr_drbg_seed(&drbg, entropy, NULL, id, id_len) == 0;
  mbedtls_ecp_group_init(&p256);
  mbedtls_ecp_group_load(&p256, MBEDTLS_ECP_DP_SECP256R1);
}

bool crypto_ok(void) { return rng_ok; }

bool crypto_reseed(void) {
  if (rng_ok && mbedtls_ctr_drbg_reseed(&drbg, NULL, 0) != 0) rng_ok = false;
  return rng_ok;
}

bool crypto_random(void *out, size_t n) {
  uint8_t *p = out;
  for (size_t left = n; left && rng_ok;) {
    size_t k = left < MBEDTLS_CTR_DRBG_MAX_REQUEST ? left : MBEDTLS_CTR_DRBG_MAX_REQUEST;
    rng(NULL, p, k);
    p += k;
    left -= k;
  }
  if (!rng_ok) memset(out, 0, n);  // never hand out a partly random buffer
  return rng_ok;
}

void crypto_sha256(const void *a, size_t alen, const void *b, size_t blen, uint8_t out[32]) {
  mbedtls_sha256_context c;
  mbedtls_sha256_init(&c);
  mbedtls_sha256_starts(&c, 0);
  mbedtls_sha256_update(&c, a, alen);
  if (b) mbedtls_sha256_update(&c, b, blen);
  mbedtls_sha256_finish(&c, out);
  mbedtls_sha256_free(&c);
}

void crypto_hmac_sha256(const uint8_t *key, size_t klen, const void *a, size_t alen,
                        const void *b, size_t blen, uint8_t out[32]) {
  mbedtls_md_context_t c;
  mbedtls_md_init(&c);
  mbedtls_md_setup(&c, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 1);
  mbedtls_md_hmac_starts(&c, key, klen);
  mbedtls_md_hmac_update(&c, a, alen);
  if (b) mbedtls_md_hmac_update(&c, b, blen);
  mbedtls_md_hmac_finish(&c, out);
  mbedtls_md_free(&c);
}

void crypto_sha512(const void *a, size_t alen, const void *b, size_t blen, uint8_t out[64]) {
  mbedtls_sha512_context c;
  mbedtls_sha512_init(&c);
  mbedtls_sha512_starts(&c, 0);
  mbedtls_sha512_update(&c, a, alen);
  if (b) mbedtls_sha512_update(&c, b, blen);
  mbedtls_sha512_finish(&c, out);
  mbedtls_sha512_free(&c);
}

bool crypto_p256_valid(const uint8_t d[32]) {
  mbedtls_mpi m;
  mbedtls_mpi_init(&m);
  bool ok = mbedtls_mpi_read_binary(&m, d, 32) == 0 && mbedtls_ecp_check_privkey(&p256, &m) == 0;
  mbedtls_mpi_free(&m);
  return ok;
}

// x, y of k * P.
static bool mul(const mbedtls_mpi *k, const mbedtls_ecp_point *p, uint8_t x[32], uint8_t y[32]) {
  mbedtls_ecp_point q;
  mbedtls_ecp_point_init(&q);
  bool ok = mbedtls_ecp_mul(&p256, &q, k, p, rng, NULL) == 0 &&
            mbedtls_mpi_write_binary(&q.MBEDTLS_PRIVATE(X), x, 32) == 0 &&
            (!y || mbedtls_mpi_write_binary(&q.MBEDTLS_PRIVATE(Y), y, 32) == 0);
  mbedtls_ecp_point_free(&q);
  return ok;
}

bool crypto_p256_pubkey(const uint8_t d[32], uint8_t x[32], uint8_t y[32]) {
  mbedtls_mpi m;
  mbedtls_mpi_init(&m);
  bool ok = mbedtls_mpi_read_binary(&m, d, 32) == 0 &&
            mbedtls_ecp_check_privkey(&p256, &m) == 0 && mul(&m, &p256.G, x, y);
  mbedtls_mpi_free(&m);
  return ok;
}

bool crypto_p256_keygen(uint8_t d[32], uint8_t x[32], uint8_t y[32]) {
  for (int i = 0; i < 16; i++) {
    crypto_random(d, 32);
    if (crypto_p256_pubkey(d, x, y)) return true;
  }
  return false;
}

// One DER INTEGER (r or s): minimal length, positive.
static size_t der_int(uint8_t *out, const uint8_t v[32]) {
  size_t i = 0;
  while (i < 31 && v[i] == 0) i++;
  size_t n = 32 - i;
  bool pad = v[i] & 0x80u;
  out[0] = 0x02;
  out[1] = (uint8_t)(n + pad);
  out[2] = 0;
  memcpy(out + 2 + pad, v + i, n);
  return 2 + pad + n;
}

size_t crypto_p256_sign(const uint8_t d[32], const uint8_t hash[32], uint8_t sig[CRYPTO_SIG_MAX]) {
  mbedtls_mpi m, r, s;
  mbedtls_mpi_init(&m);
  mbedtls_mpi_init(&r);
  mbedtls_mpi_init(&s);
  uint8_t rb[32], sb[32];
  size_t len = 0;
  if (mbedtls_mpi_read_binary(&m, d, 32) == 0 &&
      mbedtls_ecdsa_sign(&p256, &r, &s, &m, hash, 32, rng, NULL) == 0 &&
      mbedtls_mpi_write_binary(&r, rb, 32) == 0 && mbedtls_mpi_write_binary(&s, sb, 32) == 0) {
    size_t n = der_int(sig + 2, rb);
    n += der_int(sig + 2 + n, sb);
    sig[0] = 0x30;  // SEQUENCE { r, s }: at most 2 * 35 bytes, short form length
    sig[1] = (uint8_t)n;
    len = 2 + n;
  }
  mbedtls_mpi_free(&m);
  mbedtls_mpi_free(&r);
  mbedtls_mpi_free(&s);
  return len;
}

// Reads one DER INTEGER of at most 32 significant bytes into v.
static bool der_get_int(const uint8_t **p, const uint8_t *end, mbedtls_mpi *v) {
  if (end - *p < 2 || (*p)[0] != 0x02) return false;
  size_t n = (*p)[1];
  *p += 2;
  if (n == 0 || n > 33 || (size_t)(end - *p) < n) return false;
  bool ok = mbedtls_mpi_read_binary(v, *p, n) == 0;
  *p += n;
  return ok;
}

bool crypto_p256_verify(const uint8_t x[32], const uint8_t y[32], const uint8_t hash[32],
                        const uint8_t *sig, size_t sig_len) {
  if (sig_len < 8 || sig_len > CRYPTO_SIG_MAX || sig[0] != 0x30 || sig[1] != sig_len - 2) {
    return false;
  }
  mbedtls_ecp_point q;
  mbedtls_mpi r, s;
  mbedtls_ecp_point_init(&q);
  mbedtls_mpi_init(&r);
  mbedtls_mpi_init(&s);
  const uint8_t *p = sig + 2, *end = sig + sig_len;
  bool ok = der_get_int(&p, end, &r) && der_get_int(&p, end, &s) && p == end &&
            mbedtls_mpi_read_binary(&q.MBEDTLS_PRIVATE(X), x, 32) == 0 &&
            mbedtls_mpi_read_binary(&q.MBEDTLS_PRIVATE(Y), y, 32) == 0 &&
            mbedtls_mpi_lset(&q.MBEDTLS_PRIVATE(Z), 1) == 0 &&
            mbedtls_ecp_check_pubkey(&p256, &q) == 0 &&
            mbedtls_ecdsa_verify(&p256, hash, 32, &q, &r, &s) == 0;
  mbedtls_ecp_point_free(&q);
  mbedtls_mpi_free(&r);
  mbedtls_mpi_free(&s);
  return ok;
}

bool crypto_p256_ecdh(const uint8_t d[32], const uint8_t px[32], const uint8_t py[32],
                      uint8_t z[32]) {
  mbedtls_mpi m;
  mbedtls_ecp_point p;
  mbedtls_mpi_init(&m);
  mbedtls_ecp_point_init(&p);
  bool ok = mbedtls_mpi_read_binary(&m, d, 32) == 0 &&
            mbedtls_mpi_read_binary(&p.MBEDTLS_PRIVATE(X), px, 32) == 0 &&
            mbedtls_mpi_read_binary(&p.MBEDTLS_PRIVATE(Y), py, 32) == 0 &&
            mbedtls_mpi_lset(&p.MBEDTLS_PRIVATE(Z), 1) == 0 &&
            mbedtls_ecp_check_pubkey(&p256, &p) == 0 && mul(&m, &p, z, NULL);
  mbedtls_mpi_free(&m);
  mbedtls_ecp_point_free(&p);
  return ok;
}

void crypto_aes256_cbc(bool encrypt, const uint8_t key[32], const uint8_t iv[16],
                       const uint8_t *in, uint8_t *out, size_t n) {
  mbedtls_aes_context c;
  uint8_t v[16];
  memcpy(v, iv, 16);
  mbedtls_aes_init(&c);
  if (encrypt) {
    mbedtls_aes_setkey_enc(&c, key, 256);
  } else {
    mbedtls_aes_setkey_dec(&c, key, 256);
  }
  mbedtls_aes_crypt_cbc(&c, encrypt ? MBEDTLS_AES_ENCRYPT : MBEDTLS_AES_DECRYPT, n, v, in, out);
  mbedtls_aes_free(&c);
}

bool crypto_equal(const void *a, const void *b, size_t n) { return mbedtls_ct_memcmp(a, b, n) == 0; }

void crypto_wipe(void *p, size_t n) { mbedtls_platform_zeroize(p, n); }
