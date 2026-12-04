// Wire protocol between the firmware and the GUI (example/003/gui).
//
// One vendor-defined HID interface (usage page 0xFF00) with 64-byte input and
// output reports and no report IDs, so the GUI needs no driver: it talks to
// the hidraw node directly. All multi-byte values are little-endian.
//
// Host -> device (OUT report):   [0] command, [1] unused, [2..] arguments
// Device -> host (IN report):    [0] type, then
//   KT_IN_REPLY   [1] command, [2] status (0 = ok), [3..] payload
//   KT_IN_STREAM  [1] sequence, [2] touched mask, [3] over-threshold mask (low nibble) | long-press mask (high nibble),
//                 [4..7] time (ms since boot), then per channel
//                 raw u16, base u16, threshold u16   ([8..31])
//   KT_IN_EVENT   [1] channel, [2] 1 = pressed / 0 = released / 2 = long press reached, [3] unused,
//                 [4..7] time (ms), [8..11] press duration (ms, release only),
//                 [12..13] peak delta, [14..17] touch count
// Keep this file and gui/src/proto.rs in step.
#ifndef PROTO_H
#define PROTO_H

#include <stdint.h>

#define KT_PROTO_VERSION 1
#define KT_CHANNELS 4
#define KT_REPORT_SIZE 64

enum {
  KT_CMD_INFO = 0x01,
  KT_CMD_GET_CONFIG = 0x02,
  KT_CMD_SET_CONFIG = 0x03,  // applies at once, not saved
  KT_CMD_SAVE = 0x04,        // writes the current configuration to flash
  KT_CMD_DEFAULTS = 0x05,    // loads the built-in defaults (not saved)
  KT_CMD_RECALIBRATE = 0x06,
  KT_CMD_STREAM = 0x07,      // [2] = 0 off / 1 on
  KT_CMD_GET_STATS = 0x08,   // [2] = channel
  KT_CMD_CLEAR_STATS = 0x09,
  KT_CMD_BOOTSEL = 0x7F,     // reboot into the UF2 bootloader (to flash another firmware)
};

enum { KT_IN_REPLY = 0x01, KT_IN_STREAM = 0x02, KT_IN_EVENT = 0x03 };
enum { KT_EV_UP = 0, KT_EV_DOWN = 1, KT_EV_LONG = 2 };
enum { KT_OK = 0, KT_ERR_CMD = 1, KT_ERR_ARG = 2, KT_ERR_FLASH = 3 };

// Per-channel tuning, 12 bytes on the wire.
typedef struct __attribute__((packed)) {
  uint8_t enabled;       // 0 = channel not measured, never touched
  uint8_t on_pct;        // touch when delta > base * on_pct / 100 ...
  uint16_t min_delta;    // ... or this many counts, whichever is more
  uint8_t release_pct;   // release when delta < threshold * release_pct / 100 (hysteresis)
  uint8_t on_samples;    // consecutive samples over the threshold to count as touch
  uint8_t off_samples;   // consecutive samples under the release level to count as release
  uint8_t drift_shift;   // untouched baseline follows slow drift by 1/2^n per sample; 0 = frozen
  uint16_t max_hold_ms;  // touched longer than this = stuck: re-baseline; 0 = never
  uint16_t long_press_ms;  // touched this long = long press (one event per touch); 0 = off
} kt_channel_cfg_t;

// 52 bytes on the wire.
typedef struct __attribute__((packed)) {
  uint8_t period_ms;  // sampling period, 1..100
  uint8_t reps;       // charge cycles summed per measurement, 1..128 (sensitivity vs. speed)
  uint8_t reserved[2];
  kt_channel_cfg_t ch[KT_CHANNELS];
} kt_config_t;

_Static_assert(sizeof(kt_channel_cfg_t) == 12, "wire size");
_Static_assert(sizeof(kt_config_t) == 52, "wire size");

#endif  // PROTO_H
