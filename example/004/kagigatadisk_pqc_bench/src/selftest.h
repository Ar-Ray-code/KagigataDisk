// KG_SELFTEST (ctaphid.h): key generation, signing and verification of one
// credential type with a fixed, public test key, timed, with the RAM the
// key needed for it. Lets tools/kgfido.py check every algorithm on the
// real hardware without a touch and without using any of the key's secrets.
#ifndef SELFTEST_H
#define SELFTEST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "pqc.h"

#define SELFTEST_MSG_MAX 1024
#define SELFTEST_HDR 36

// req = [type, message]. Writes the response (ctaphid.h) to out and returns
// its length (at least 1: the status byte).
size_t selftest_run(const uint8_t *req, size_t len, uint8_t *out, size_t cap,
                    pqc_progress_fn progress);

#endif  // SELFTEST_H
