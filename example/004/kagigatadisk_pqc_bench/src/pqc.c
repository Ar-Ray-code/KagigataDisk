#include "pqc.h"

#include <string.h>

#include "crypto.h"
#include "pico/time.h"

// The mldsa-native API for both levels (as its examples/monolithic_build_multilevel).
#define MLD_CONFIG_PARAMETER_SET 44
#include "mldsa_native.h"
#undef MLD_CONFIG_PARAMETER_SET
#undef MLD_H
#define MLD_CONFIG_PARAMETER_SET 65
#include "mldsa_native.h"
#undef MLD_CONFIG_PARAMETER_SET

_Static_assert(PQC_PK_MAX == MLDSA65_PUBLICKEYBYTES && PQC_SIG_MAX == MLDSA65_BYTES,
               "ML-DSA-65 is the largest level built");
_Static_assert(PQC_SEED_LEN == MLDSA_SEEDBYTES && MLDSA_RNDBYTES == 32, "FIPS 204 sizes");

// ---------------------------------------------------------------------------
// Arena for mldsa-native's temporaries (MLD_CUSTOM_ALLOC / MLD_CUSTOM_FREE).
// Blocks are handed out bottom-up and released in any order; space is
// reclaimed once everything above a block is free too (mldsa-native frees in
// reverse order anyway). Every top-level call starts with an empty arena.
// ---------------------------------------------------------------------------
#define ARENA_ALIGN 32u  // MLD_DEFAULT_ALIGN
#define ARENA_SIZE (13u * 1024u)
#define ARENA_BLOCKS 32u

_Static_assert(ARENA_SIZE >= MLD_TOTAL_ALLOC_65_SIGN && ARENA_SIZE >= MLD_TOTAL_ALLOC_65_KEYPAIR &&
                   ARENA_SIZE >= MLD_TOTAL_ALLOC_65_VERIFY,
               "the arena holds the largest ML-DSA-65 operation (MLD_CONFIG_REDUCE_RAM)");

static uint8_t arena[ARENA_SIZE] __attribute__((aligned(ARENA_ALIGN)));
static struct {
  uint32_t off;
  bool freed;
} blocks[ARENA_BLOCKS];
static uint32_t nblocks, top, high;

static void arena_reset(void) {
  nblocks = 0;
  top = 0;
}

void *pqc_arena_alloc(size_t n) {
  size_t size = (n + ARENA_ALIGN - 1u) & ~(size_t)(ARENA_ALIGN - 1u);
  if (nblocks == ARENA_BLOCKS || size > ARENA_SIZE - top) return NULL;
  blocks[nblocks].off = top;
  blocks[nblocks].freed = false;
  nblocks++;
  void *p = arena + top;
  top += (uint32_t)size;
  if (top > high) high = top;
  return p;
}

void pqc_arena_free(void *p) {
  for (uint32_t i = nblocks; i-- > 0;) {
    if (arena + blocks[i].off == p) {
      blocks[i].freed = true;
      break;
    }
  }
  while (nblocks && blocks[nblocks - 1u].freed) top = blocks[--nblocks].off;
}

size_t pqc_arena_size(void) { return ARENA_SIZE; }
size_t pqc_arena_high_water(void) { return high; }

// ---------------------------------------------------------------------------
// Signing hook (MLD_CONFIG_SIGN_HOOK_ATTEMPT)
// ---------------------------------------------------------------------------
static pqc_progress_fn progress_cb;
static pqc_sign_stats_t last;  // of the last pqc_sign (pqc_last_sign)

int pqc_sign_attempt(uint16_t attempt) {
  (void)attempt;
  last.attempts++;
  return progress_cb && !progress_cb();
}

void pqc_last_sign(pqc_sign_stats_t *s) { *s = last; }
void pqc_clear_last_sign(void) { memset(&last, 0, sizeof(last)); }

// ---------------------------------------------------------------------------
// Keys and signatures
// ---------------------------------------------------------------------------
static uint8_t sk[MLDSA65_SECRETKEYBYTES];  // expanded secret key, wiped after use
static uint8_t pk_scratch[MLDSA65_PUBLICKEYBYTES];

size_t pqc_pk_len(pqc_level_t l) {
  return l == PQC_MLDSA44 ? MLDSA44_PUBLICKEYBYTES : MLDSA65_PUBLICKEYBYTES;
}

size_t pqc_sig_len(pqc_level_t l) { return l == PQC_MLDSA44 ? MLDSA44_BYTES : MLDSA65_BYTES; }

static int keypair(pqc_level_t l, uint8_t *pk, const uint8_t seed[PQC_SEED_LEN]) {
  arena_reset();
  return l == PQC_MLDSA44 ? mldsa44_keypair_internal(pk, sk, seed)
                          : mldsa65_keypair_internal(pk, sk, seed);
}

int pqc_pubkey(pqc_level_t l, const uint8_t seed[PQC_SEED_LEN], uint8_t *pk) {
  int r = keypair(l, pk, seed);
  crypto_wipe(sk, sizeof(sk));
  return r == 0 ? PQC_OK : PQC_ERR;
}

// M' prefix of pure ML-DSA (FIPS 204 Algorithm 2, line 10): 0 || |ctx| || ctx.
static size_t domain_prefix(uint8_t pre[2 + PQC_CTX_MAX], const uint8_t *ctx, size_t ctx_len) {
  pre[0] = 0;
  pre[1] = (uint8_t)ctx_len;
  if (ctx_len) memcpy(pre + 2, ctx, ctx_len);
  return 2 + ctx_len;
}

int pqc_sign(pqc_level_t l, const uint8_t seed[PQC_SEED_LEN], const uint8_t *ctx, size_t ctx_len,
             const uint8_t *m, size_t m_len, uint8_t *sig, pqc_progress_fn progress) {
  if (ctx_len > PQC_CTX_MAX) return PQC_ERR;
  uint8_t pre[2 + PQC_CTX_MAX], rnd[MLDSA_RNDBYTES];
  size_t pre_len = domain_prefix(pre, ctx, ctx_len);
  int st = PQC_ERR;
  uint64_t t0;
  pqc_clear_last_sign();
  if (!crypto_random(rnd, sizeof(rnd))) goto out;  // hedged signing (FIPS 204 3.4)
  t0 = time_us_64();
  if (keypair(l, pk_scratch, seed) != 0) goto out;
  last.expand_us = (uint32_t)(time_us_64() - t0);
  if (progress && !progress()) {
    st = PQC_CANCELLED;
    goto out;
  }
  arena_reset();
  progress_cb = progress;
  int r = l == PQC_MLDSA44 ? mldsa44_signature_internal(sig, m, m_len, pre, pre_len, rnd, sk, 0)
                           : mldsa65_signature_internal(sig, m, m_len, pre, pre_len, rnd, sk, 0);
  progress_cb = NULL;
  st = r == 0 ? PQC_OK : r == MLD_ERR_SIGNING_PAUSED ? PQC_CANCELLED : PQC_ERR;
out:
  crypto_wipe(sk, sizeof(sk));
  crypto_wipe(rnd, sizeof(rnd));
  return st;
}

bool pqc_verify(pqc_level_t l, const uint8_t *pk, const uint8_t *ctx, size_t ctx_len,
                const uint8_t *m, size_t m_len, const uint8_t *sig) {
  arena_reset();
  int r = l == PQC_MLDSA44 ? mldsa44_verify(sig, m, m_len, ctx, ctx_len, pk)
                           : mldsa65_verify(sig, m, m_len, ctx, ctx_len, pk);
  return r == 0;
}
