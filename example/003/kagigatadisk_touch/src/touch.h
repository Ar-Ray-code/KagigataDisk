// Four independent capacitive touch channels on the card-edge GPIO contacts.
// No extra parts: each pin is driven low, released to its internal pull-up,
// and the time it takes to read high is counted (touch.c). A finger adds
// capacitance, which makes that time grow. Everything that decides what
// counts as a touch comes from the tuning in kt_config_t (proto.h).
#ifndef TOUCH_H
#define TOUCH_H

#include <stdbool.h>
#include <stdint.h>

#include "proto.h"

typedef struct {
  uint32_t count;       // completed + current touches since boot / clear
  uint32_t last_ms;     // duration of the last completed touch
  uint32_t max_ms;      // longest touch
  uint32_t total_ms;    // summed touch time
  uint32_t long_count;  // touches that reached the long-press time
  uint16_t last_peak;   // largest delta (counts over baseline) of the last touch
} touch_stats_t;

// One finished measurement round, for the stream.
typedef struct {
  uint16_t raw[KT_CHANNELS];
  uint16_t base[KT_CHANNELS];
  uint16_t thr[KT_CHANNELS];
  uint8_t touched;  // debounced state, bit per channel
  uint8_t over;     // over the threshold right now, no debounce
  uint8_t long_press;  // touched for at least long_press_ms (while still held)
} touch_frame_t;

// Called when a touch begins (KT_EV_DOWN), reaches its long-press time
// (KT_EV_LONG, once per touch) and ends (KT_EV_UP, with the duration and peak).
typedef void (*touch_event_cb)(uint8_t ch, uint8_t kind, uint32_t t_ms, uint32_t dur_ms,
                               uint16_t peak, uint32_t count);

void touch_init(const kt_config_t *cfg);
void touch_set_config(const kt_config_t *cfg);
void touch_set_event_cb(touch_event_cb cb);

// Measures all channels when the sampling period is up. True when a new frame
// was produced (read it with touch_frame()).
bool touch_poll(void);
const touch_frame_t *touch_frame(void);

// Re-measures every untouched level from scratch (keep fingers off).
void touch_recalibrate(void);

const touch_stats_t *touch_stats(uint8_t ch);
void touch_clear_stats(void);

// Clamps a configuration into the ranges the engine accepts.
void touch_sanitize(kt_config_t *cfg);
void touch_default_config(kt_config_t *cfg);

#endif  // TOUCH_H
