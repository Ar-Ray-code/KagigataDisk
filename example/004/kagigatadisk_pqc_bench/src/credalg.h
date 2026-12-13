// Credential key types: how a credential's key pair is derived, what its
// COSE_Key looks like and how it signs authenticatorData || clientDataHash.
//
//   type                COSE alg  public key (COSE_Key)       signature
//   ------------------  --------  --------------------------  ----------------------------
//   CRED_ES256           -7       EC2 P-256 x, y              DER ECDSA (<= 72 bytes)
//   CRED_MLDSA44        -48       AKP pub (1312 bytes)        ML-DSA-44 (2420)
//   CRED_MLDSA65        -49       AKP pub (1952 bytes)        ML-DSA-65 (3309)
//   CRED_MLDSA44_ES256  -54 (*)   AKP pub mldsaPK || 04|x|y   ML-DSA-44 || DER ECDSA
//   CRED_MLDSA65_ES256  -55 (*)   AKP pub mldsaPK || 04|x|y   ML-DSA-65 || DER ECDSA
//
// ML-DSA-44/65 and the AKP key type (kty 7, "pub" -1) are RFC 9964, as
// registered by IANA. ML-DSA signs with an empty context string, as RFC 9964
// requires.
// (*) Composite ML-DSA (RFC 10073) for JOSE/COSE is still a draft
// (draft-ietf-jose-pq-composite-sigs-07); -54 and -55 are the values it asks
// IANA for, not yet assigned: KGFIDO_COSE_MLDSA44_ES256 / _65_ES256 change
// them, KGFIDO_COMPOSITE=OFF leaves both algorithms out. Signing follows
// RFC 10073 section 3.2 with an empty application context:
//   M'       = "CompositeAlgorithmSignatures2025" || Label || 0x00 || PH(M)
//   mldsaSig = ML-DSA.Sign(mldsaSK, M', ctx = Label)
//   tradSig  = ECDSA-P256-SHA256(ecSK, M')
// with PH SHA-256 (44) / SHA-512 (65) and the labels in credalg.c.
//
// Every key is derived from seed_key (ctap2.c, from the master secret), the
// rpIdHash and the credential ID's nonce, so nothing but the credential ID is
// ever stored for a credential:
//   msg(i)       = rpIdHash | nonce | type | i
//   ECDSA scalar = HMAC-SHA-256(seed_key, msg(i)), first i in 0..7 that is valid
//   ML-DSA seed  = HMAC-SHA-256(seed_key, msg(0x80))   (xi of FIPS 204 KeyGen_internal)
#ifndef CREDALG_H
#define CREDALG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cbor.h"
#include "crypto.h"
#include "pqc.h"

typedef enum {
  CRED_NONE = 0,
  CRED_ES256 = 1,
  CRED_MLDSA44 = 2,
  CRED_MLDSA65 = 3,
  CRED_MLDSA44_ES256 = 4,
  CRED_MLDSA65_ES256 = 5,
} cred_type_t;

#define COSE_ES256 (-7)
#define COSE_MLDSA44 (-48)
#define COSE_MLDSA65 (-49)

// Largest public key and signature of any type (composite ML-DSA-65 + ES256).
#define CREDALG_PK_MAX (PQC_PK_MAX + 65)
#define CREDALG_SIG_MAX (PQC_SIG_MAX + CRYPTO_SIG_MAX)
// Largest COSE_Key: map(3) + kty + alg + "pub" + bstr header.
#define CREDALG_COSE_MAX (CREDALG_PK_MAX + 16)

// The enabled types, in the order getInfo lists them.
size_t credalg_list(cred_type_t out[8]);
// The type for a COSE algorithm, CRED_NONE if not supported (or disabled).
cred_type_t credalg_from_cose(int64_t alg);
int32_t credalg_cose(cred_type_t t);
const char *credalg_name(cred_type_t t);
bool credalg_is_pqc(cred_type_t t);

// A credential's private key material, derived when needed and wiped after.
typedef struct {
  cred_type_t type;
  uint8_t ec[32];                  // ES256 and composite
  uint8_t mldsa_seed[PQC_SEED_LEN];  // ML-DSA and composite
} credkey_t;

bool credkey_derive(const uint8_t seed_key[32], const uint8_t rp_id_hash[32],
                    const uint8_t nonce[32], cred_type_t type, credkey_t *k);
void credkey_wipe(credkey_t *k);

// The raw public key: 04|x|y (ES256), the ML-DSA public key, or their
// concatenation mldsaPK || 04|x|y (composite). Returns its length, 0 on failure.
size_t credkey_pubkey(const credkey_t *k, uint8_t out[CREDALG_PK_MAX]);
// The public key as a COSE_Key.
bool credkey_put_cose(const credkey_t *k, cbor_w *w);

// Signs m (authenticatorData || clientDataHash). Returns a CTAP2 status:
// CTAP2_OK, CTAP2_ERR_KEEPALIVE_CANCEL (progress returned false) or
// CTAP1_ERR_OTHER.
uint8_t credkey_sign(const credkey_t *k, const uint8_t *m, size_t m_len,
                     uint8_t sig[CREDALG_SIG_MAX], size_t *sig_len, pqc_progress_fn progress);
// Checks a signature from credkey_sign against the raw public key (self test).
bool credalg_verify(cred_type_t t, const uint8_t *pk, size_t pk_len, const uint8_t *m,
                    size_t m_len, const uint8_t *sig, size_t sig_len);

#endif  // CREDALG_H
