// The RP2350's hardware TRNG, the entropy source of crypto.c's DRBG. Kept
// apart from crypto.c so the host test build (test/host) can put the OS's
// random numbers in its place.
//
// Read straight from the TRNG with all its health tests on (von Neumann
// balancer, CRNGT, autocorrelation) plus a check for repeated output; a
// failing block slows the sampling down and is retried, up to a limit.
#ifndef TRNG_H
#define TRNG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void trng_init(void);
// Fills out with len bytes that passed the health tests; false if the TRNG
// keeps failing them.
bool trng_read(uint8_t *out, size_t len);
// Something unique to this chip, for the DRBG's personalization string.
size_t trng_personalization(uint8_t *out, size_t cap);

#endif  // TRNG_H
