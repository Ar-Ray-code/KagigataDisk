// Status LEDs:
//   PIN_LED_TOUCH (LED1) - lit while any channel is touched
//   PIN_LED_HOST  (LED2) - flashes on every command from the GUI
//   PIN_LED_BEAT  (LED3) - 1 Hz heartbeat (the firmware is running)
// All three flash together for a moment before rebooting into the bootloader.
#ifndef LED_H
#define LED_H

#include <stdbool.h>

void led_init(void);
void led_update(bool any_touched);  // call often from the main loop
void led_note_host(void);
void led_set_bootsel(bool on);

#endif  // LED_H
