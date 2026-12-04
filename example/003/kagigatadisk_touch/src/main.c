// RP2350 "kagigatadisk_touch": KagigataDisk as a four-channel capacitive touch
// sensor. The four card-edge GPIO contacts are independent channels
// (touch.c); every threshold, debounce and filter is tuned live from the GUI
// (example/003/gui) over one vendor HID interface (host_link.c, proto.h) and
// can be saved to flash (settings.c).
//
// Going back to another firmware needs no BOOTSEL pad: the GUI's "Flash other
// firmware" button (or tools/boot0.sh) sends KT_CMD_BOOTSEL, which reboots
// into the RP2350 UF2 bootloader.
#include "board_config.h"
#include "host_link.h"
#include "led.h"
#include "pico/stdlib.h"
#include "settings.h"
#include "touch.h"
#include "tusb.h"

int main(void) {
  led_init();
  kt_config_t cfg;
  // The sector sits right above the end of the firmware's flash. A firmware
  // grown into it must not read it - but still runs USB, so it can always
  // be replaced.
  extern char __flash_binary_end;
  if ((uintptr_t)&__flash_binary_end - XIP_BASE <= SETTINGS_FLASH_OFFSET) {
    settings_load(&cfg);
  } else {
    touch_default_config(&cfg);
  }
  touch_init(&cfg);
  host_link_init(&cfg);
  tusb_init();

  for (;;) {
    tud_task();
    if (touch_poll()) host_link_frame_ready();
    host_link_task();
    led_update(touch_frame()->touched != 0);
  }
}
