#include "led.h"

#include "board_config.h"
#include "hardware/gpio.h"
#include "pico/time.h"

#define LED_HOST_HOLD_MS 40u
#define LED_BEAT_MS 500u
#define LED_BOOT_TOGGLE_MS 80u

static bool bootsel;
static absolute_time_t host_off_at;

static void led_setup(uint pin) {
  gpio_init(pin);
  gpio_set_dir(pin, GPIO_OUT);
  gpio_put(pin, 0);
}

void led_init(void) {
  led_setup(PIN_LED_TOUCH);
  led_setup(PIN_LED_HOST);
  led_setup(PIN_LED_BEAT);
  host_off_at = nil_time;
}

void led_note_host(void) { host_off_at = make_timeout_time_ms(LED_HOST_HOLD_MS); }
void led_set_bootsel(bool on) { bootsel = on; }

void led_update(bool any_touched) {
  absolute_time_t now = get_absolute_time();
  uint32_t ms = to_ms_since_boot(now);
  if (bootsel) {
    bool on = (ms / LED_BOOT_TOGGLE_MS) & 1u;
    gpio_put(PIN_LED_TOUCH, on);
    gpio_put(PIN_LED_HOST, on);
    gpio_put(PIN_LED_BEAT, on);
    return;
  }
  gpio_put(PIN_LED_TOUCH, any_touched);
  gpio_put(PIN_LED_HOST, absolute_time_diff_us(now, host_off_at) > 0);
  gpio_put(PIN_LED_BEAT, (ms / LED_BEAT_MS) & 1u);
}
