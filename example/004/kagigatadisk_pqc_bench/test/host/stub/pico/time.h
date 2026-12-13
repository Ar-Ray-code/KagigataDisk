// Host build (test/host): the part of pico-sdk's pico/time.h the firmware uses.
#ifndef PICO_TIME_H
#define PICO_TIME_H

#include <stdbool.h>
#include <stdint.h>

typedef uint64_t absolute_time_t;

uint64_t time_us_64(void);
static inline absolute_time_t get_absolute_time(void) { return time_us_64(); }
static inline absolute_time_t make_timeout_time_ms(uint32_t ms) { return time_us_64() + 1000u * (uint64_t)ms; }
static inline bool time_reached(absolute_time_t t) { return time_us_64() >= t; }
static inline uint32_t to_ms_since_boot(absolute_time_t t) { return (uint32_t)(t / 1000u); }

#endif
