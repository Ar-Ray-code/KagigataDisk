#include "touch.h"

#include <string.h>

#include "board_config.h"
#include "hardware/gpio.h"
#include "hardware/structs/sio.h"
#include "hardware/sync.h"
#include "pico/time.h"

#define TOUCH_MAX_LOOPS 1000u  // per charge cycle; a pin held low by a finger to GND stops here
#define TOUCH_DISCHARGE_US 3

static const uint8_t gpios[KT_CHANNELS] = {KGTOUCH_GPIOS};

typedef struct {
  uint32_t base;
  uint32_t raw;
  bool touched;
  bool over;
  uint8_t on_run;
  uint8_t off_run;
  uint32_t t_down;
  uint32_t peak;
  bool long_fired;
} chan_t;

static kt_config_t cfg;
static chan_t ch[KT_CHANNELS];
static touch_stats_t stats[KT_CHANNELS];
static touch_frame_t frame;
static touch_event_cb event_cb;
static absolute_time_t next_at;

void touch_default_config(kt_config_t *c) {
  memset(c, 0, sizeof *c);
  c->period_ms = 5;
  c->reps = 32;
  for (int i = 0; i < KT_CHANNELS; i++) {
    c->ch[i] = (kt_channel_cfg_t){
        .enabled = 1,
        .on_pct = 5,
        .min_delta = 8,
        .release_pct = 60,
        .on_samples = 3,
        .off_samples = 3,
        .drift_shift = 6,
        .max_hold_ms = 0,
        .long_press_ms = 0,
    };
  }
}

static uint8_t clamp8(uint8_t v, uint8_t lo, uint8_t hi) { return v < lo ? lo : v > hi ? hi : v; }

void touch_sanitize(kt_config_t *c) {
  c->period_ms = clamp8(c->period_ms, 1, 100);
  c->reps = clamp8(c->reps, 1, 128);
  c->reserved[0] = c->reserved[1] = 0;
  for (int i = 0; i < KT_CHANNELS; i++) {
    kt_channel_cfg_t *k = &c->ch[i];
    k->enabled = k->enabled ? 1 : 0;
    k->on_pct = clamp8(k->on_pct, 1, 250);
    if (k->min_delta < 1) k->min_delta = 1;
    if (k->min_delta > 10000) k->min_delta = 10000;
    k->release_pct = clamp8(k->release_pct, 10, 100);
    k->on_samples = clamp8(k->on_samples, 1, 50);
    k->off_samples = clamp8(k->off_samples, 1, 50);
    k->drift_shift = clamp8(k->drift_shift, 0, 12);
    if (k->long_press_ms > 60000) k->long_press_ms = 60000;
  }
}

// One charge: release the (discharged) pin and count until it reads high.
// From RAM, with interrupts off, so the count is not skewed by a flash cache
// miss or an IRQ.
static uint32_t __no_inline_not_in_flash_func(charge)(uint32_t mask) {
  uint32_t n = 0;
  sio_hw->gpio_oe_clr = mask;
  while (!(sio_hw->gpio_in & mask) && ++n < TOUCH_MAX_LOOPS) {
  }
  return n;
}

static uint32_t measure(uint8_t gpio) {
  uint32_t mask = 1u << gpio, total = 0;
  for (int r = 0; r < cfg.reps; r++) {
    sio_hw->gpio_clr = mask;
    sio_hw->gpio_oe_set = mask;
    busy_wait_us_32(TOUCH_DISCHARGE_US);
    uint32_t irq = save_and_disable_interrupts();
    total += charge(mask);
    restore_interrupts(irq);
  }
  return total;  // the pin is left as an input with its pull-up
}

static uint32_t threshold(const kt_channel_cfg_t *k, uint32_t base) {
  uint32_t t = base * k->on_pct / 100u;
  return t > k->min_delta ? t : k->min_delta;
}

static void emit(uint8_t i, uint8_t kind, uint32_t now, uint32_t dur) {
  if (event_cb) event_cb(i, kind, now, dur, (uint16_t)(ch[i].peak > 0xFFFF ? 0xFFFF : ch[i].peak),
                         stats[i].count);
}

static void release(uint8_t i, uint32_t now) {
  chan_t *c = &ch[i];
  uint32_t dur = now - c->t_down;
  c->touched = false;
  c->long_fired = false;
  c->on_run = c->off_run = 0;
  touch_stats_t *s = &stats[i];
  s->last_ms = dur;
  s->total_ms += dur;
  if (dur > s->max_ms) s->max_ms = dur;
  s->last_peak = (uint16_t)(c->peak > 0xFFFF ? 0xFFFF : c->peak);
  emit(i, KT_EV_UP, now, dur);
}

static void rebase(uint8_t i) {
  uint32_t lo = UINT32_MAX;
  for (int k = 0; k < 4; k++) {
    uint32_t v = measure(gpios[i]);
    if (v < lo) lo = v;
  }
  ch[i].base = ch[i].raw = lo;
}

void touch_recalibrate(void) {
  uint32_t now = to_ms_since_boot(get_absolute_time());
  for (uint8_t i = 0; i < KT_CHANNELS; i++) {
    if (ch[i].touched) release(i, now);
    ch[i].over = false;
    ch[i].on_run = ch[i].off_run = 0;
    if (cfg.ch[i].enabled) rebase(i);
  }
}

void touch_set_config(const kt_config_t *c) {
  bool reps_changed = c->reps != cfg.reps;
  cfg = *c;
  touch_sanitize(&cfg);
  // The counts scale with reps, so the untouched level must be measured again.
  if (reps_changed) touch_recalibrate();
  for (uint8_t i = 0; i < KT_CHANNELS; i++) {
    if (!cfg.ch[i].enabled) {
      if (ch[i].touched) release(i, to_ms_since_boot(get_absolute_time()));
      ch[i].over = false;
    }
  }
}

void touch_set_event_cb(touch_event_cb cb) { event_cb = cb; }

void touch_init(const kt_config_t *c) {
  for (uint8_t i = 0; i < KT_CHANNELS; i++) {
    gpio_init(gpios[i]);  // SIO input, output value 0
    gpio_pull_up(gpios[i]);
  }
  cfg = *c;
  touch_sanitize(&cfg);
  touch_clear_stats();
  touch_recalibrate();
  next_at = get_absolute_time();
}

static void step(uint8_t i, uint32_t now) {
  chan_t *c = &ch[i];
  const kt_channel_cfg_t *k = &cfg.ch[i];
  uint32_t raw = measure(gpios[i]);
  c->raw = raw;
  uint32_t thr = threshold(k, c->base);
  uint32_t rel = thr * k->release_pct / 100u;
  uint32_t delta = raw > c->base ? raw - c->base : 0;
  c->over = delta > thr;

  if (!c->touched) {
    if (raw <= c->base) {
      c->base = raw;  // finger lifted or drift down: follow at once
    } else if (!c->over && k->drift_shift) {
      // Slow drift up, so an approaching finger still shows as a step but
      // warming or humidity is followed.
      c->base += (raw - c->base + ((1u << k->drift_shift) - 1u)) >> k->drift_shift;
    }
    if (c->over) {
      if (c->on_run < 255) c->on_run++;
      if (c->on_run >= k->on_samples) {
        c->touched = true;
        c->off_run = 0;
        c->t_down = now;
        c->peak = delta;
        stats[i].count++;
        c->long_fired = false;
        emit(i, KT_EV_DOWN, now, 0);
      }
    } else {
      c->on_run = 0;
    }
  } else {
    if (delta > c->peak) c->peak = delta;
    if (delta < rel) {
      if (++c->off_run >= k->off_samples) release(i, now);
    } else {
      c->off_run = 0;
    }
    if (c->touched && k->long_press_ms && !c->long_fired && now - c->t_down >= k->long_press_ms) {
      c->long_fired = true;
      stats[i].long_count++;
      emit(i, KT_EV_LONG, now, now - c->t_down);
    }
    // Stuck (e.g. something rests on the contacts): accept it as the new
    // untouched level.
    if (c->touched && k->max_hold_ms && now - c->t_down >= k->max_hold_ms) {
      release(i, now);
      c->base = raw;
    }
  }
}

bool touch_poll(void) {
  if (absolute_time_diff_us(get_absolute_time(), next_at) > 0) return false;
  next_at = make_timeout_time_ms(cfg.period_ms);
  uint32_t now = to_ms_since_boot(get_absolute_time());
  for (uint8_t i = 0; i < KT_CHANNELS; i++) {
    if (cfg.ch[i].enabled) step(i, now);
  }
  uint8_t touched = 0, over = 0, lng = 0;
  for (uint8_t i = 0; i < KT_CHANNELS; i++) {
    const chan_t *c = &ch[i];
    uint32_t raw = c->raw > 0xFFFF ? 0xFFFF : c->raw;
    uint32_t base = c->base > 0xFFFF ? 0xFFFF : c->base;
    uint32_t thr = threshold(&cfg.ch[i], c->base);
    frame.raw[i] = (uint16_t)raw;
    frame.base[i] = (uint16_t)base;
    frame.thr[i] = (uint16_t)(thr > 0xFFFF ? 0xFFFF : thr);
    if (c->touched) touched |= 1u << i;
    if (c->over) over |= 1u << i;
    if (c->touched && c->long_fired) lng |= 1u << i;
  }
  frame.touched = touched;
  frame.over = over;
  frame.long_press = lng;
  return true;
}

const touch_frame_t *touch_frame(void) { return &frame; }

const touch_stats_t *touch_stats(uint8_t i) { return &stats[i < KT_CHANNELS ? i : 0]; }

void touch_clear_stats(void) { memset(stats, 0, sizeof stats); }
