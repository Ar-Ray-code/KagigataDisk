// KG_BENCH (ctaphid.h): repeats key generation, signing and verification of
// one credential type and returns the time of every operation, for
// tools/kgfido.py bench. Like KG_SELFTEST it uses public test keys (a
// different one per iteration), never one of the key's secrets, and needs no
// touch.
#ifndef BENCH_H
#define BENCH_H

#include <stddef.h>
#include <stdint.h>

#include "pqc.h"

#define BENCH_REQ_LEN 9  // [type, iters u16le, msg_len u16le, first u32le]
#define BENCH_ITERS_MAX 400  // the records fit one CTAPHID message
#define BENCH_MSG_MAX 1024
#define BENCH_HDR 24
#define BENCH_REC 18
#define BENCH_CANCELLED 0x01  // flags: stopped early by CANCEL

// Iteration i (0-based) uses test key number first + i and a message made
// from that number, so a long run split over several requests (first = the
// iterations already done) never repeats a key.
//
// Response (little-endian):
//   header [status u8, type u8, flags u8, 0, iters u16, msg_len u16,
//           clk_hz u32, stack_used u32, arena_used u32, pk_len u16, sig_len u16]
//   then one record per iteration done:
//          [keygen_us u32, expand_us u32, sign_us u32, verify_us u32,
//           attempts u8, verified u8]
// keygen = deriving the key from its seed and computing the public key;
// sign includes expand (rebuilding the ML-DSA secret key from its 32-byte
// seed, as every signature of the firmware does); attempts = ML-DSA
// rejection-sampling iterations (0 for ES256). Returns the response length
// (at least 1: the status byte).
size_t bench_run(const uint8_t *req, size_t len, uint8_t *out, size_t cap, uint32_t clk_hz,
                 pqc_progress_fn progress);

#endif  // BENCH_H
