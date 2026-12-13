#include "credalg.h"

#include <string.h>

#include "ctap2.h"
#include "kgfido_config.h"

#define COSE_KTY_EC2 2
#define COSE_KTY_AKP 7  // RFC 9964
#define COSE_CRV_P256 1

#define EC_PK_LEN 65  // 04 | x | y

// RFC 10073 section 3.2 (and draft-ietf-jose-pq-composite-sigs-07 table 6).
static const char composite_prefix[] = "CompositeAlgorithmSignatures2025";
static const char label_44[] = "COMPSIG-MLDSA44-ECDSA-P256-SHA256";
static const char label_65[] = "COMPSIG-MLDSA65-ECDSA-P256-SHA512";

typedef struct {
  cred_type_t type;
  int32_t cose;
  const char *name;
} alg_t;

static const alg_t algs[] = {
    {CRED_ES256, COSE_ES256, "ES256"},
    {CRED_MLDSA44, COSE_MLDSA44, "ML-DSA-44"},
    {CRED_MLDSA65, COSE_MLDSA65, "ML-DSA-65"},
#if KGFIDO_COMPOSITE
    {CRED_MLDSA44_ES256, KGFIDO_COSE_MLDSA44_ES256, "ML-DSA-44-ES256"},
    {CRED_MLDSA65_ES256, KGFIDO_COSE_MLDSA65_ES256, "ML-DSA-65-ES256"},
#endif
};
#define NALGS (sizeof(algs) / sizeof(algs[0]))

static const alg_t *find(cred_type_t t) {
  for (size_t i = 0; i < NALGS; i++) {
    if (algs[i].type == t) return &algs[i];
  }
  return NULL;
}

size_t credalg_list(cred_type_t out[8]) {
  for (size_t i = 0; i < NALGS; i++) out[i] = algs[i].type;
  return NALGS;
}

cred_type_t credalg_from_cose(int64_t alg) {
  for (size_t i = 0; i < NALGS; i++) {
    if (algs[i].cose == alg) return algs[i].type;
  }
  return CRED_NONE;
}

int32_t credalg_cose(cred_type_t t) {
  const alg_t *a = find(t);
  return a ? a->cose : 0;
}

const char *credalg_name(cred_type_t t) {
  const alg_t *a = find(t);
  return a ? a->name : "?";
}

bool credalg_is_pqc(cred_type_t t) { return t != CRED_ES256 && find(t) != NULL; }

static bool has_ec(cred_type_t t) {
  return t == CRED_ES256 || t == CRED_MLDSA44_ES256 || t == CRED_MLDSA65_ES256;
}

static bool has_mldsa(cred_type_t t) { return t != CRED_ES256; }

static pqc_level_t level(cred_type_t t) {
  return t == CRED_MLDSA44 || t == CRED_MLDSA44_ES256 ? PQC_MLDSA44 : PQC_MLDSA65;
}

static bool composite(cred_type_t t) { return t == CRED_MLDSA44_ES256 || t == CRED_MLDSA65_ES256; }

// ---------------------------------------------------------------------------
// Keys
// ---------------------------------------------------------------------------
bool credkey_derive(const uint8_t seed_key[32], const uint8_t rp_id_hash[32],
                    const uint8_t nonce[32], cred_type_t type, credkey_t *k) {
  memset(k, 0, sizeof(*k));
  if (!find(type)) return false;
  k->type = type;
  uint8_t msg[32 + 32 + 1 + 1];
  memcpy(msg, rp_id_hash, 32);
  memcpy(msg + 32, nonce, 32);
  msg[64] = (uint8_t)type;
  bool ok = true;
  if (has_ec(type)) {
    ok = false;
    for (uint8_t i = 0; i < 8 && !ok; i++) {
      msg[65] = i;
      crypto_hmac_sha256(seed_key, 32, msg, sizeof(msg), NULL, 0, k->ec);
      ok = crypto_p256_valid(k->ec);
    }
  }
  if (ok && has_mldsa(type)) {
    msg[65] = 0x80;
    crypto_hmac_sha256(seed_key, 32, msg, sizeof(msg), NULL, 0, k->mldsa_seed);
  }
  if (!ok) credkey_wipe(k);
  return ok;
}

void credkey_wipe(credkey_t *k) { crypto_wipe(k, sizeof(*k)); }

size_t credkey_pubkey(const credkey_t *k, uint8_t out[CREDALG_PK_MAX]) {
  size_t n = 0;
  if (has_mldsa(k->type)) {
    if (pqc_pubkey(level(k->type), k->mldsa_seed, out) != PQC_OK) return 0;
    n = pqc_pk_len(level(k->type));
  }
  if (has_ec(k->type)) {
    out[n] = 0x04;
    if (!crypto_p256_pubkey(k->ec, out + n + 1, out + n + 33)) return 0;
    n += EC_PK_LEN;
  }
  return n;
}

bool credkey_put_cose(const credkey_t *k, cbor_w *w) {
  static uint8_t pk[CREDALG_PK_MAX];  // 2 KB: off the stack
  size_t n = credkey_pubkey(k, pk);
  if (!n) return false;
  if (k->type == CRED_ES256) {
    cbw_map(w, 5);
    cbw_int(w, 1);  // kty
    cbw_int(w, COSE_KTY_EC2);
    cbw_int(w, 3);  // alg
    cbw_int(w, COSE_ES256);
    cbw_int(w, -1);  // crv
    cbw_int(w, COSE_CRV_P256);
    cbw_int(w, -2);  // x
    cbw_bytes(w, pk + 1, 32);
    cbw_int(w, -3);  // y
    cbw_bytes(w, pk + 33, 32);
  } else {
    cbw_map(w, 3);
    cbw_int(w, 1);  // kty
    cbw_int(w, COSE_KTY_AKP);
    cbw_int(w, 3);  // alg
    cbw_int(w, credalg_cose(k->type));
    cbw_int(w, -1);  // pub
    cbw_bytes(w, pk, n);
  }
  return true;
}

// ---------------------------------------------------------------------------
// Signatures
// ---------------------------------------------------------------------------
// The composite message representative M' (RFC 10073 3.2, empty ctx) and
// the label, which is also the ML-DSA context string.
static size_t composite_m(cred_type_t t, const uint8_t *m, size_t m_len,
                          uint8_t out[32 + 33 + 1 + 64], const char **label) {
  *label = t == CRED_MLDSA44_ES256 ? label_44 : label_65;
  size_t n = 0;
  memcpy(out, composite_prefix, sizeof(composite_prefix) - 1);
  n += sizeof(composite_prefix) - 1;
  memcpy(out + n, *label, strlen(*label));
  n += strlen(*label);
  out[n++] = 0;  // len(ctx)
  if (t == CRED_MLDSA44_ES256) {
    crypto_sha256(m, m_len, NULL, 0, out + n);
    n += 32;
  } else {
    crypto_sha512(m, m_len, NULL, 0, out + n);
    n += 64;
  }
  return n;
}

uint8_t credkey_sign(const credkey_t *k, const uint8_t *m, size_t m_len,
                     uint8_t sig[CREDALG_SIG_MAX], size_t *sig_len, pqc_progress_fn progress) {
  *sig_len = 0;
  uint8_t hash[32];
  if (k->type == CRED_ES256) {
    crypto_sha256(m, m_len, NULL, 0, hash);
    *sig_len = crypto_p256_sign(k->ec, hash, sig);
    return *sig_len ? CTAP2_OK : CTAP1_ERR_OTHER;
  }
  pqc_level_t l = level(k->type);
  const uint8_t *msg = m, *ctx = NULL;
  size_t msg_len = m_len, ctx_len = 0;
  uint8_t mp[32 + 33 + 1 + 64];
  if (composite(k->type)) {
    const char *label;
    msg_len = composite_m(k->type, m, m_len, mp, &label);
    msg = mp;
    ctx = (const uint8_t *)label;
    ctx_len = strlen(label);
  }
  int r = pqc_sign(l, k->mldsa_seed, ctx, ctx_len, msg, msg_len, sig, progress);
  if (r == PQC_CANCELLED) return CTAP2_ERR_KEEPALIVE_CANCEL;
  if (r != PQC_OK) return CTAP1_ERR_OTHER;
  size_t n = pqc_sig_len(l);
  if (composite(k->type)) {
    crypto_sha256(mp, msg_len, NULL, 0, hash);
    size_t e = crypto_p256_sign(k->ec, hash, sig + n);
    if (!e) return CTAP1_ERR_OTHER;
    n += e;
  }
  *sig_len = n;
  return CTAP2_OK;
}

bool credalg_verify(cred_type_t t, const uint8_t *pk, size_t pk_len, const uint8_t *m,
                    size_t m_len, const uint8_t *sig, size_t sig_len) {
  uint8_t hash[32];
  if (t == CRED_ES256) {
    if (pk_len != EC_PK_LEN || pk[0] != 0x04) return false;
    crypto_sha256(m, m_len, NULL, 0, hash);
    return crypto_p256_verify(pk + 1, pk + 33, hash, sig, sig_len);
  }
  if (!find(t)) return false;
  pqc_level_t l = level(t);
  size_t mpk = pqc_pk_len(l), msig = pqc_sig_len(l);
  if (!composite(t)) {
    return pk_len == mpk && sig_len == msig && pqc_verify(l, pk, NULL, 0, m, m_len, sig);
  }
  if (pk_len != mpk + EC_PK_LEN || pk[mpk] != 0x04 || sig_len <= msig) return false;
  uint8_t mp[32 + 33 + 1 + 64];
  const char *label;
  size_t mp_len = composite_m(t, m, m_len, mp, &label);
  crypto_sha256(mp, mp_len, NULL, 0, hash);
  return pqc_verify(l, pk, (const uint8_t *)label, strlen(label), mp, mp_len, sig) &&
         crypto_p256_verify(pk + mpk + 1, pk + mpk + 33, hash, sig + msig, sig_len - msig);
}
