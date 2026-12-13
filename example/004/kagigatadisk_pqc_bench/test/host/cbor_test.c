// cbor.c with the byte string sizes ML-DSA brings: headers 0x58 (1-byte
// length), 0x59 (2-byte: public keys and signatures of 1-4 KB) and 0x5A
// (4-byte), the writer running out of room, and the reader refusing lengths
// that run past the end.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cbor.h"

static int failures;
#define CHECK(c)                                              \
  do {                                                        \
    if (!(c)) {                                               \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);     \
      failures++;                                             \
    }                                                         \
  } while (0)

static uint8_t buf[80000], data[70000];

static void roundtrip(size_t n, uint8_t head0, size_t head_len) {
  cbor_w w;
  cbw_init(&w, buf, sizeof(buf));
  cbw_bytes(&w, data, n);
  CHECK(!w.err);
  CHECK(w.len == head_len + n);
  CHECK(buf[0] == head0);
  cbor_r r;
  cbr_init(&r, buf, w.len);
  const uint8_t *p;
  size_t got;
  CHECK(cbr_bytes(&r, &p, &got));
  CHECK(got == n && p == buf + head_len && memcmp(p, data, n) == 0);
  CHECK(cbr_peek(&r) == 0xFF);
  // The same item cut short by one byte is refused, not read past its end.
  cbr_init(&r, buf, w.len - 1);
  CHECK(!cbr_bytes(&r, &p, &got) && r.status == CBOR_ERR_INVALID);
  cbr_init(&r, buf, w.len - 1);
  CHECK(!cbr_skip(&r) && r.status == CBOR_ERR_INVALID);
}

int main(void) {
  for (size_t i = 0; i < sizeof(data); i++) data[i] = (uint8_t)(i * 7 + 3);

  roundtrip(0, 0x40, 1);
  roundtrip(23, 0x57, 1);
  roundtrip(24, 0x58, 2);
  roundtrip(255, 0x58, 2);
  roundtrip(256, 0x59, 3);
  roundtrip(1312, 0x59, 3);  // ML-DSA-44 public key
  roundtrip(1952, 0x59, 3);  // ML-DSA-65 public key
  roundtrip(2017, 0x59, 3);  // composite ML-DSA-65 + P-256 public key
  roundtrip(2420, 0x59, 3);  // ML-DSA-44 signature
  roundtrip(3309, 0x59, 3);  // ML-DSA-65 signature
  roundtrip(3381, 0x59, 3);  // composite signature, longest ECDSA part
  roundtrip(65535, 0x59, 3);
  roundtrip(65536, 0x5A, 5);

  // 2-byte length header bytes, big-endian.
  cbor_w w;
  cbw_init(&w, buf, sizeof(buf));
  cbw_bytes(&w, data, 3309);
  CHECK(buf[1] == 0x0C && buf[2] == 0xED);

  // A writer without room sets err and writes nothing past cap.
  memset(buf, 0xEE, 4000);
  cbw_init(&w, buf, 3311);
  cbw_bytes(&w, data, 3309);
  CHECK(w.err);
  CHECK(buf[3311] == 0xEE);
  cbw_init(&w, buf, 3312);
  cbw_bytes(&w, data, 3309);
  CHECK(!w.err && w.len == 3312);

  // Nested: a COSE_Key-like map holding a 1952-byte bstr, skipped as a whole.
  cbw_init(&w, buf, sizeof(buf));
  cbw_map(&w, 3);
  cbw_int(&w, 1);
  cbw_int(&w, 7);
  cbw_int(&w, 3);
  cbw_int(&w, -49);
  cbw_int(&w, -1);
  cbw_bytes(&w, data, 1952);
  cbw_uint(&w, 42);
  cbor_r r;
  cbr_init(&r, buf, w.len);
  CHECK(cbr_skip(&r));
  uint64_t v;
  CHECK(cbr_uint(&r, &v) && v == 42);
  CHECK(buf[4] == 0x38 && buf[5] == 0x30);  // -49

  // A length claiming more than the input holds (0x5A, 4 GB).
  static const uint8_t huge[] = {0x5A, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
  const uint8_t *p;
  size_t got;
  cbr_init(&r, huge, sizeof(huge));
  CHECK(!cbr_bytes(&r, &p, &got) && r.status == CBOR_ERR_INVALID);

  printf(failures ? "cbor_test: %d FAILED\n" : "cbor_test: ok\n", failures);
  return failures != 0;
}
