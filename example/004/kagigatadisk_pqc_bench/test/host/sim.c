// Host simulator of the key (test/host): the firmware's own ctap2.c,
// credalg.c, pqc.c + mldsa-native, crypto.c + Mbed TLS, store.c and cbor.c,
// with the hardware below them replaced: flash by RAM (one run = one
// power-up), the TRNG by getrandom(), a touch by "always touched", USB by
// frames on stdin/stdout. tools/kgfido.py --sim runs its tests against it.
//
// Frames (lengths big-endian):
//   request   cmd (1) | len (4) | data
//   response  len (4) | data
// cmd: 0x10 CTAP2 (data = command byte + CBOR, as CTAPHID_CBOR), 0x72 KG_INFO,
// 0x73 KG_SELFTEST, 0x74 KG_BENCH, and for the tests 0x7D "cancel the next command after
// data[0] keepalives" and 0x7E stats [touches u32, keepalives u32] (big-endian).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <time.h>

#include "crypto.h"
#include "ctap2.h"
#include "ctaphid.h"
#include "fstore.h"
#include "pico/time.h"
#include "pqc.h"
#include "selftest.h"
#include "bench.h"
#include "stack.h"
#include "store.h"
#include "trng.h"

// --- time -------------------------------------------------------------------
static struct timespec t_start;

uint64_t time_us_64(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (uint64_t)(t.tv_sec - t_start.tv_sec) * 1000000u + (uint64_t)(t.tv_nsec / 1000) -
         (uint64_t)(t_start.tv_nsec / 1000);
}

// --- TRNG -------------------------------------------------------------------
void trng_init(void) {}

bool trng_read(uint8_t *out, size_t len) {
  while (len) {
    ssize_t n = getrandom(out, len, 0);
    if (n <= 0) return false;
    out += n;
    len -= (size_t)n;
  }
  return true;
}

size_t trng_personalization(uint8_t *out, size_t cap) {
  static const char id[] = "host-sim";
  size_t n = sizeof(id) - 1 < cap ? sizeof(id) - 1 : cap;
  memcpy(out, id, n);
  return n;
}

// --- flash store in RAM -------------------------------------------------------
#define SIM_KEYS 64
static uint32_t fs_key[SIM_KEYS];
static uint8_t fs_data[SIM_KEYS][FS_SECTOR];
static int fs_n;

void fstore_init(void) {}
void fstore_format(void) { fs_n = 0; }

const uint8_t *fstore_lookup(uint32_t key) {
  for (int i = 0; i < fs_n; i++) {
    if (fs_key[i] == key) return fs_data[i];
  }
  return NULL;
}

bool fstore_write(uint32_t key, const uint8_t *data) {
  for (int i = 0; i < fs_n; i++) {
    if (fs_key[i] == key) {
      memcpy(fs_data[i], data, FS_SECTOR);
      return true;
    }
  }
  if (fs_n == SIM_KEYS) return false;
  fs_key[fs_n] = key;
  memcpy(fs_data[fs_n++], data, FS_SECTOR);
  return true;
}

// --- CTAPHID and the stack --------------------------------------------------
static uint32_t touches, keepalives;
static int cancel_after = -1;  // keepalives before a simulated CANCEL, -1: none

uint8_t ctaphid_wait_up(void) {
  touches++;
  return CTAP2_OK;
}

bool ctaphid_processing(void) {
  keepalives++;
  if (cancel_after == 0) return false;
  if (cancel_after > 0) cancel_after--;
  return true;
}

size_t stack_size(void) { return 0; }
size_t stack_used(void) { return 0; }

// --- frames -------------------------------------------------------------------
static bool read_all(void *p, size_t n) { return fread(p, 1, n, stdin) == n; }

static void reply(const uint8_t *p, size_t n) {
  uint8_t h[4] = {(uint8_t)(n >> 24), (uint8_t)(n >> 16), (uint8_t)(n >> 8), (uint8_t)n};
  fwrite(h, 1, 4, stdout);
  fwrite(p, 1, n, stdout);
  fflush(stdout);
}

int main(void) {
  clock_gettime(CLOCK_MONOTONIC, &t_start);
  crypto_init();
  store_init();
  ctap2_init();
  static uint8_t req[CTAP2_MSG_MAX], resp[CTAP2_MSG_MAX];
  for (;;) {
    uint8_t h[5];
    if (!read_all(h, 5)) return 0;
    uint32_t n = (uint32_t)h[1] << 24 | (uint32_t)h[2] << 16 | (uint32_t)h[3] << 8 | h[4];
    if (n > sizeof(req) || !read_all(req, n)) return 1;
    size_t out = 0;
    switch (h[0]) {
      case 0x10:
        out = n ? ctap2_handle(req, n, resp, sizeof(resp)) : 0;
        cancel_after = -1;
        break;
      case 0x72: {
        int k = snprintf((char *)resp, sizeof(resp),
                         "kagigatadisk_pqc_bench host-sim rk=%d/%d counter=%lu pin=%s maxmsg=%u "
                         "arena=%u/%u",
                         store_rk_count(), STORE_RK_MAX, (unsigned long)store_counter(),
                         store_pin_is_set() ? "set" : "unset", (unsigned)CTAP2_MSG_MAX,
                         (unsigned)pqc_arena_high_water(), (unsigned)pqc_arena_size());
        out = k > 0 ? (size_t)k : 0;
        break;
      }
      case 0x73:
        out = n >= 1 && n <= 1 + SELFTEST_MSG_MAX
                  ? selftest_run(req, n, resp, sizeof(resp), ctaphid_processing)
                  : 0;
        break;
      case 0x74:
        out = bench_run(req, n, resp, sizeof(resp), 0, ctaphid_processing);
        break;
      case 0x7D:
        cancel_after = n ? req[0] : 0;
        break;
      case 0x7E:
        for (int i = 0; i < 4; i++) {
          resp[i] = (uint8_t)(touches >> (24 - 8 * i));
          resp[4 + i] = (uint8_t)(keepalives >> (24 - 8 * i));
        }
        out = 8;
        break;
      default:
        break;
    }
    reply(resp, out);
  }
}
