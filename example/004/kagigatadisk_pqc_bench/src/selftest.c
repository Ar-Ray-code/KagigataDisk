#include "selftest.h"

#include <string.h>

#include "credalg.h"
#include "ctap2.h"
#include "pico/time.h"
#include "stack.h"

static void put32(uint8_t *p, uint32_t v) {
  for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static void put16(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
}

static uint32_t since(uint64_t t0) { return (uint32_t)(time_us_64() - t0); }

size_t selftest_run(const uint8_t *req, size_t len, uint8_t *out, size_t cap,
                    pqc_progress_fn progress) {
  static const char label[] = "kgfido self test";  // the test key: public on purpose
  memset(out, 0, SELFTEST_HDR);
  cred_type_t type = (cred_type_t)req[0];
  const uint8_t *m = req + 1;
  size_t m_len = len - 1;
  out[1] = (uint8_t)type;
  if (credalg_cose(type) == 0) {
    out[0] = CTAP2_ERR_UNSUPPORTED_ALGORITHM;
    return 1;
  }
  if (cap < SELFTEST_HDR + CREDALG_PK_MAX + CREDALG_SIG_MAX) {
    out[0] = CTAP1_ERR_OTHER;
    return 1;
  }

  uint8_t seed_key[32], rp_id_hash[32], nonce[32] = {0};
  crypto_sha256(label, sizeof(label) - 1, NULL, 0, seed_key);
  crypto_sha256("selftest.invalid", 16, NULL, 0, rp_id_hash);
  credkey_t key;
  if (!credkey_derive(seed_key, rp_id_hash, nonce, type, &key)) {
    out[0] = CTAP1_ERR_OTHER;
    return 1;
  }

  uint8_t *pk = out + SELFTEST_HDR;
  uint64_t t0 = time_us_64();
  size_t pk_len = credkey_pubkey(&key, pk);
  uint32_t pubkey_us = since(t0);
  uint8_t *sig = pk + pk_len;
  size_t sig_len = 0;
  uint8_t st = pk_len ? CTAP2_OK : CTAP1_ERR_OTHER;
  t0 = time_us_64();
  if (st == CTAP2_OK) st = credkey_sign(&key, m, m_len, sig, &sig_len, progress);
  uint32_t sign_us = since(t0);
  credkey_wipe(&key);
  if (st != CTAP2_OK) {
    out[0] = st;
    return 1;
  }
  t0 = time_us_64();
  bool ok = credalg_verify(type, pk, pk_len, m, m_len, sig, sig_len);
  uint32_t verify_us = since(t0);

  out[0] = CTAP2_OK;
  out[2] = ok;
  put32(out + 4, pubkey_us);
  put32(out + 8, sign_us);
  put32(out + 12, verify_us);
  put32(out + 16, (uint32_t)stack_used());
  put32(out + 20, (uint32_t)stack_size());
  put32(out + 24, (uint32_t)pqc_arena_high_water());
  put32(out + 28, (uint32_t)pqc_arena_size());
  put16(out + 32, (uint32_t)pk_len);
  put16(out + 34, (uint32_t)sig_len);
  return SELFTEST_HDR + pk_len + sig_len;
}
