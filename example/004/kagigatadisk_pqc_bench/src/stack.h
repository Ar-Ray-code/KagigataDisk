// The firmware's main stack (main.c). pico-sdk's default is the 4 KB
// SCRATCH_Y bank with no limit set, too small for ML-DSA next to Mbed TLS:
// main() moves onto a larger stack in RAM, sets the Cortex-M33's MSPLIM to
// its bottom (an overflow faults instead of overwriting memory) and fills it
// with a pattern, so how deep it has ever been used can be measured.
#ifndef STACK_H
#define STACK_H

#include <stddef.h>

#define STACK_SIZE (32u * 1024u)

size_t stack_size(void);
// Deepest use since power-up (bytes from the top that are no longer the fill pattern).
size_t stack_used(void);

#endif  // STACK_H
