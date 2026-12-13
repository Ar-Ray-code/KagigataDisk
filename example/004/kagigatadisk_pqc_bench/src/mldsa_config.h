// mldsa-native configuration (MLD_CONFIG_FILE) for this firmware: ML-DSA-44
// and ML-DSA-65 in one image (a "multilevel" build, see mldsa_build.c), the
// portable C code only (no native backend exists for the Cortex-M33), and
// these options:
//
//   MLD_CONFIG_REDUCE_RAM         the matrix A is expanded row by row while
//                                 signing instead of all at once: ML-DSA-65
//                                 signing needs ~12 KB instead of ~68 KB.
//   MLD_CONFIG_CUSTOM_ALLOC_FREE  the large temporaries come from a fixed
//                                 arena in pqc.c, not from the stack, and the
//                                 arena's high-water mark is reported.
//   MLD_CONFIG_NO_RANDOMIZED_API  only keypair_internal / signature_internal:
//                                 the 32-byte seed (key generation) and rnd
//                                 (hedged signing) come from pqc.c, which
//                                 takes them from the TRNG-seeded DRBG.
//   MLD_CONFIG_SIGN_HOOK_ATTEMPT  called before every rejection-sampling
//                                 attempt: CTAPHID KEEPALIVE(PROCESSING) is
//                                 sent from there, and a CANCEL stops signing.
#ifndef MLD_CONFIG_H
#define MLD_CONFIG_H

#ifndef MLD_CONFIG_PARAMETER_SET
#error "MLD_CONFIG_PARAMETER_SET must be set by the including file (mldsa_build.c / pqc.c)"
#endif

// Functions are mldsa44_* and mldsa65_* (the multilevel build appends the level).
#define MLD_CONFIG_NAMESPACE_PREFIX mldsa
#define MLD_CONFIG_MULTILEVEL_BUILD
// Everything but the public API stays inside mldsa_build.c.
#define MLD_CONFIG_INTERNAL_API_QUALIFIER static

#define MLD_CONFIG_REDUCE_RAM
#define MLD_CONFIG_NO_RANDOMIZED_API

#if !defined(__ASSEMBLER__)
#include <stddef.h>
#include <stdint.h>

// pqc.c: a LIFO arena. NULL when it is exhausted (mldsa-native then returns
// MLD_ERR_OUT_OF_MEMORY). Blocks come back zeroized by mldsa-native.
void *pqc_arena_alloc(size_t n);
void pqc_arena_free(void *p);
#define MLD_CONFIG_CUSTOM_ALLOC_FREE
#define MLD_CUSTOM_ALLOC(v, T, N) T *(v) = (T *)pqc_arena_alloc(sizeof(T) * (N))
#define MLD_CUSTOM_FREE(v, T, N) pqc_arena_free(v)

// pqc.c: non-zero stops signing (MLD_ERR_SIGNING_PAUSED), used for CANCEL.
int pqc_sign_attempt(uint16_t attempt);
#define MLD_CONFIG_SIGN_HOOK_ATTEMPT
static inline int mld_sign_hook_attempt(uint16_t attempt) { return pqc_sign_attempt(attempt); }
#endif

#endif  // MLD_CONFIG_H
