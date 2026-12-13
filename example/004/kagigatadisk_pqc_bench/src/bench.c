#include "bench.h"

#include <string.h>

#include "credalg.h"
#include "ctap2.h"
#include "pico/time.h"
#include "stack.h"

_Static_assert(BENCH_HDR + BENCH_ITERS_MAX * BENCH_REC <= CTAP2_MSG_MAX, "one CTAPHID message");

static void put32(uint8_t *p, uint32_t v) {
  for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static void put16(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
}

static uint32_t since(uint64_t t0) { return (uint32_t)(time_us_64() - t0); }

static uint8_t pk[CREDALG_PK_MAX], sig[CREDALG_SIG_MAX], msg[BENCH_MSG_MAX];

size_t bench_run(const uint8_t *req, size_t len, uint8_t *out, size_t cap, uint32_t clk_hz,
                 pqc_progress_fn progress) {
  static const char label[] = "kgfido bench";  // the test keys: public on purpose
  memset(out, 0, BENCH_HDR);
  out[0] = CTAP1_ERR_INVALID_LENGTH;
  if (len != BENCH_REQ_LEN) return 1;
  cred_type_t type = (cred_type_t)req[0];
  uint32_t iters = (uint32_t)req[1] | (uint32_t)req[2] << 8;
  uint32_t msg_len = (uint32_t)req[3] | (uint32_t)req[4] << 8;
  uint32_t first = (uint32_t)req[5] | (uint32_t)req[6] << 8 | (uint32_t)req[7] << 16 |
                   (uint32_t)req[8] << 24;
  out[1] = (uint8_t)type;
  if (credalg_cose(type) == 0) {
    out[0] = CTAP2_ERR_UNSUPPORTED_ALGORITHM;
    return 1;
  }
  out[0] = CTAP1_ERR_INVALID_PARAMETER;
  if (iters < 1 || iters > BENCH_ITERS_MAX || msg_len > BENCH_MSG_MAX ||
      cap < BENCH_HDR + iters * BENCH_REC)
    return 1;

  uint8_t seed_key[32], rp_id_hash[32], nonce[32] = {0};
  crypto_sha256(label, sizeof(label) - 1, NULL, 0, seed_key);
  crypto_sha256("bench.invalid", 13, NULL, 0, rp_id_hash);

  uint8_t st = CTAP2_OK, flags = 0;
  size_t pk_len = 0, sig_len = 0;
  uint32_t done = 0;
  for (; done < iters; done++) {
    if (progress && !progress()) {
      flags |= BENCH_CANCELLED;
      break;
    }
    uint32_t n = first + done;  // a new key and a new message every iteration
    put32(nonce, n);
    for (uint32_t j = 0; j < msg_len; j++) msg[j] = (uint8_t)(j * 31u + n);
    if (msg_len >= 4) put32(msg, n);

    credkey_t key;
    uint64_t t0 = time_us_64();
    bool derived = credkey_derive(seed_key, rp_id_hash, nonce, type, &key);
    pk_len = derived ? credkey_pubkey(&key, pk) : 0;
    uint32_t keygen_us = since(t0);
    if (!pk_len) {
      credkey_wipe(&key);
      st = CTAP1_ERR_OTHER;
      break;
    }
    if (progress && !progress()) {
      credkey_wipe(&key);
      flags |= BENCH_CANCELLED;
      break;
    }
    pqc_clear_last_sign();
    t0 = time_us_64();
    size_t sl = 0;
    uint8_t s = credkey_sign(&key, msg, msg_len, sig, &sl, progress);
    uint32_t sign_us = since(t0);
    credkey_wipe(&key);
    if (s == CTAP2_ERR_KEEPALIVE_CANCEL) {
      flags |= BENCH_CANCELLED;
      break;
    }
    if (s != CTAP2_OK) {
      st = s;
      break;
    }
    sig_len = sl;  // reported from completed runs only
    pqc_sign_stats_t ps;
    pqc_last_sign(&ps);
    if (progress && !progress()) {
      flags |= BENCH_CANCELLED;
      break;
    }
    t0 = time_us_64();
    bool ok = credalg_verify(type, pk, pk_len, msg, msg_len, sig, sig_len);
    uint32_t verify_us = since(t0);

    uint8_t *r = out + BENCH_HDR + done * BENCH_REC;
    put32(r, keygen_us);
    put32(r + 4, ps.expand_us);
    put32(r + 8, sign_us);
    put32(r + 12, verify_us);
    r[16] = (uint8_t)(ps.attempts > 255 ? 255 : ps.attempts);
    r[17] = ok;
  }
  crypto_wipe(sig, sizeof(sig));

  out[0] = st;
  out[2] = flags;
  put16(out + 4, iters);
  put16(out + 6, msg_len);
  put32(out + 8, clk_hz);
  put32(out + 12, (uint32_t)stack_used());
  put32(out + 16, (uint32_t)pqc_arena_high_water());
  put16(out + 20, (uint32_t)pk_len);
  put16(out + 22, (uint32_t)sig_len);
  return BENCH_HDR + done * BENCH_REC;
}
