// ML-DSA (FIPS 204) on mldsa-native, for the PQC credentials (credalg.c).
//
// A key is only ever kept as its 32-byte seed xi (FIPS 204 Algorithm 6,
// ML-DSA.KeyGen_internal): the 2560/4032-byte secret key is expanded from it
// in RAM for each signature and wiped right after. Signing is the hedged
// variant (rnd from the TRNG-seeded DRBG) of pure ML-DSA with a context
// string (FIPS 204 Algorithm 2).
//
// mldsa-native's large temporaries come from a fixed arena here instead of
// the stack (mldsa_config.h); pqc_arena_high_water() reports how much of it
// the biggest operation so far needed.
#ifndef PQC_H
#define PQC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { PQC_MLDSA44 = 0, PQC_MLDSA65 = 1 } pqc_level_t;

#define PQC_SEED_LEN 32
#define PQC_PK_MAX 1952   // ML-DSA-65
#define PQC_SIG_MAX 3309  // ML-DSA-65
#define PQC_CTX_MAX 255

// Return codes.
#define PQC_OK 0
#define PQC_ERR (-1)        // out of arena memory, bad arguments, RNG failure
#define PQC_CANCELLED (-2)  // the progress callback asked to stop

size_t pqc_pk_len(pqc_level_t l);
size_t pqc_sig_len(pqc_level_t l);

// Called before every rejection-sampling attempt of a signature (a few per
// signature on average) and between key expansion and signing. Returning
// false cancels the operation. May be NULL.
typedef bool (*pqc_progress_fn)(void);

// The public key (pqc_pk_len bytes) of the key with this seed.
int pqc_pubkey(pqc_level_t l, const uint8_t seed[PQC_SEED_LEN], uint8_t *pk);

// ML-DSA.Sign(sk(seed), m, ctx): writes pqc_sig_len(l) bytes to sig.
int pqc_sign(pqc_level_t l, const uint8_t seed[PQC_SEED_LEN], const uint8_t *ctx, size_t ctx_len,
             const uint8_t *m, size_t m_len, uint8_t *sig, pqc_progress_fn progress);

// ML-DSA.Verify(pk, m, sig, ctx). Only the self test uses it.
bool pqc_verify(pqc_level_t l, const uint8_t *pk, const uint8_t *ctx, size_t ctx_len,
                const uint8_t *m, size_t m_len, const uint8_t *sig);

// What the last pqc_sign did, for KG_BENCH: the time it took to expand the
// secret key from its seed (included in the signing time) and the number of
// rejection-sampling attempts (FIPS 204 Algorithm 7's loop; on average 4.25
// for ML-DSA-44 and 5.1 for ML-DSA-65).
typedef struct {
  uint32_t expand_us;
  uint32_t attempts;
} pqc_sign_stats_t;
void pqc_last_sign(pqc_sign_stats_t *s);
void pqc_clear_last_sign(void);

size_t pqc_arena_size(void);
size_t pqc_arena_high_water(void);

#endif  // PQC_H
