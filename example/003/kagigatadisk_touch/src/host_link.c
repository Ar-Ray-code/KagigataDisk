#include "host_link.h"

#include <string.h>

#include "board_config.h"
#include "led.h"
#include "pico/bootrom.h"
#include "pico/time.h"
#include "pico/unique_id.h"
#include "settings.h"
#include "touch.h"
#include "tusb.h"

#define RPT KT_REPORT_SIZE
#define RXQ_LEN 8
#define EVQ_LEN 16
#define BOOTSEL_DELAY_MS 150

static kt_config_t cfg;  // what the engine runs now (not necessarily saved)

// ---------------------------------------------------------------------------
// Receive queue, filled from TinyUSB's callback (inside tud_task)
// ---------------------------------------------------------------------------
static uint8_t rxq[RXQ_LEN][RPT];
static uint8_t rxq_head, rxq_tail;

void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type,
                           const uint8_t *buffer, uint16_t bufsize) {
  (void)instance;
  (void)report_id;
  (void)report_type;
  uint8_t next = (uint8_t)((rxq_head + 1u) % RXQ_LEN);
  if (next == rxq_tail) return;  // full: dropped
  memset(rxq[rxq_head], 0, RPT);
  memcpy(rxq[rxq_head], buffer, bufsize < RPT ? bufsize : RPT);
  rxq_head = next;
}

// ---------------------------------------------------------------------------
// Touch events, queued from the engine and sent in order
// ---------------------------------------------------------------------------
typedef struct {
  uint8_t ch, kind;
  uint32_t t_ms, dur_ms, count;
  uint16_t peak;
} event_t;
static event_t evq[EVQ_LEN];
static uint8_t ev_head, ev_tail;

static void on_event(uint8_t ch, uint8_t kind, uint32_t t_ms, uint32_t dur_ms, uint16_t peak,
                     uint32_t count) {
  uint8_t next = (uint8_t)((ev_head + 1u) % EVQ_LEN);
  if (next == ev_tail) return;  // full: the stats still hold the totals
  evq[ev_head] = (event_t){ch, kind, t_ms, dur_ms, count, peak};
  ev_head = next;
}

// ---------------------------------------------------------------------------
// Output
// ---------------------------------------------------------------------------
static uint8_t reply[RPT];
static bool reply_pending;
static bool stream_on;
static bool frame_pending;
static uint8_t stream_seq;
static bool bootsel_pending;
static absolute_time_t bootsel_at;

static void put16(uint8_t *p, uint16_t v) {
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
}
static void put32(uint8_t *p, uint32_t v) {
  put16(p, (uint16_t)v);
  put16(p + 2, (uint16_t)(v >> 16));
}

static uint8_t *begin_reply(uint8_t cmd, uint8_t status) {
  memset(reply, 0, RPT);
  reply[0] = KT_IN_REPLY;
  reply[1] = cmd;
  reply[2] = status;
  reply_pending = true;
  return reply + 3;
}

static void handle(const uint8_t *in) {
  uint8_t cmd = in[0];
  led_note_host();
  switch (cmd) {
    case KT_CMD_INFO: {
      uint8_t *p = begin_reply(cmd, KT_OK);
      static const uint8_t gpios[KT_CHANNELS] = {KGTOUCH_GPIOS};
      p[0] = KT_PROTO_VERSION;
      p[1] = KT_CHANNELS;
      memcpy(p + 2, gpios, KT_CHANNELS);
      put32(p + 6, to_ms_since_boot(get_absolute_time()));
      strncpy((char *)p + 10, KGTOUCH_FW_VERSION, 20);
      break;
    }
    case KT_CMD_GET_CONFIG:
      memcpy(begin_reply(cmd, KT_OK), &cfg, sizeof cfg);
      break;
    case KT_CMD_SET_CONFIG: {
      kt_config_t c;
      memcpy(&c, in + 2, sizeof c);
      touch_sanitize(&c);
      cfg = c;
      touch_set_config(&cfg);
      memcpy(begin_reply(cmd, KT_OK), &cfg, sizeof cfg);
      break;
    }
    case KT_CMD_SAVE:
      begin_reply(cmd, settings_save(&cfg) ? KT_OK : KT_ERR_FLASH);
      break;
    case KT_CMD_DEFAULTS:
      touch_default_config(&cfg);
      touch_set_config(&cfg);
      memcpy(begin_reply(cmd, KT_OK), &cfg, sizeof cfg);
      break;
    case KT_CMD_RECALIBRATE:
      touch_recalibrate();
      begin_reply(cmd, KT_OK);
      break;
    case KT_CMD_STREAM:
      stream_on = in[2] != 0;
      begin_reply(cmd, KT_OK);
      break;
    case KT_CMD_GET_STATS: {
      if (in[2] >= KT_CHANNELS) {
        begin_reply(cmd, KT_ERR_ARG);
        break;
      }
      const touch_stats_t *s = touch_stats(in[2]);
      uint8_t *p = begin_reply(cmd, KT_OK);
      p[0] = in[2];
      put32(p + 1, s->count);
      put32(p + 5, s->last_ms);
      put32(p + 9, s->max_ms);
      put32(p + 13, s->total_ms);
      put16(p + 17, s->last_peak);
      put32(p + 19, s->long_count);
      break;
    }
    case KT_CMD_CLEAR_STATS:
      touch_clear_stats();
      begin_reply(cmd, KT_OK);
      break;
    case KT_CMD_BOOTSEL:
      begin_reply(cmd, KT_OK);
      led_set_bootsel(true);
      bootsel_pending = true;
      bootsel_at = make_timeout_time_ms(BOOTSEL_DELAY_MS);
      break;
    default:
      begin_reply(cmd, KT_ERR_CMD);
      break;
  }
}

void host_link_init(const kt_config_t *c) {
  cfg = *c;
  touch_set_event_cb(on_event);
}

void host_link_frame_ready(void) { frame_pending = true; }

static void send_event(const event_t *e) {
  uint8_t r[RPT] = {0};
  r[0] = KT_IN_EVENT;
  r[1] = e->ch;
  r[2] = e->kind;
  put32(r + 4, e->t_ms);
  put32(r + 8, e->dur_ms);
  put16(r + 12, e->peak);
  put32(r + 14, e->count);
  tud_hid_report(0, r, RPT);
}

static void send_frame(void) {
  const touch_frame_t *f = touch_frame();
  uint8_t r[RPT] = {0};
  r[0] = KT_IN_STREAM;
  r[1] = stream_seq++;
  r[2] = f->touched;
  r[3] = (uint8_t)((f->over & 0x0F) | (f->long_press << 4));
  put32(r + 4, to_ms_since_boot(get_absolute_time()));
  for (int i = 0; i < KT_CHANNELS; i++) {
    put16(r + 8 + 6 * i, f->raw[i]);
    put16(r + 10 + 6 * i, f->base[i]);
    put16(r + 12 + 6 * i, f->thr[i]);
  }
  tud_hid_report(0, r, RPT);
}

void host_link_task(void) {
  if (bootsel_pending) {
    if (!reply_pending && time_reached(bootsel_at) && tud_hid_ready()) {
      reset_usb_boot(0, 0);  // the RP2350 UF2 drive appears; does not return
    }
  } else if (!reply_pending && rxq_tail != rxq_head) {
    uint8_t pkt[RPT];
    memcpy(pkt, rxq[rxq_tail], RPT);
    rxq_tail = (uint8_t)((rxq_tail + 1u) % RXQ_LEN);
    handle(pkt);
  }

  if (!tud_hid_ready()) return;
  if (reply_pending) {
    tud_hid_report(0, reply, RPT);
    reply_pending = false;
  } else if (ev_tail != ev_head) {
    send_event(&evq[ev_tail]);
    ev_tail = (uint8_t)((ev_tail + 1u) % EVQ_LEN);
  } else if (stream_on && frame_pending) {
    send_frame();
    frame_pending = false;
  }
}
