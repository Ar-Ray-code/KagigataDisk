#include "trng.h"

#include <string.h>

#include "crypto.h"
#include "hardware/resets.h"
#include "hardware/structs/trng.h"
#include "pico/time.h"
#include "pico/unique_id.h"

#define TRNG_ISR_ERRORS 0x0Eu  // VN_ERR | CRNGT_ERR | AUTOCORR_ERR
#define TRNG_ISR_EHR_VALID 0x01u
#define TRNG_SAMPLE_START 0x400u  // rng_clk cycles between ROSC samples
#define TRNG_SAMPLE_MAX 0x10000u  // slowest tried before giving up
#define TRNG_TIMEOUT_US 1000000u

static uint32_t trng_sample = TRNG_SAMPLE_START;
static uint32_t trng_last[6];

// Configures and starts sampling. after_error: the TRNG's own reset first,
// the only way to clear AUTOCORR_ERR.
static void trng_restart(bool after_error) {
  trng_hw->rnd_source_enable = 0;
  if (after_error) {
    trng_hw->trng_sw_reset = 1;
    busy_wait_us_32(10);
  }
  trng_hw->rng_imr = 0xFu;  // polled, no interrupts
  trng_hw->trng_config = 0;
  trng_hw->sample_cnt1 = trng_sample;
  trng_hw->trng_debug_control = 0;  // every health test on
  trng_hw->rng_icr = 0xFu;
  trng_hw->rnd_source_enable = 1;
}

// One 192-bit EHR block that passed the hardware tests and differs word for
// word from the previous one. A failure slows the sampling down (adjacent
// samples correlate less) and retries; false once even the slowest fails.
static bool trng_block(uint32_t out[6]) {
  while (trng_sample <= TRNG_SAMPLE_MAX) {
    absolute_time_t until = make_timeout_time_us(TRNG_TIMEOUT_US);
    uint32_t isr;
    while (!((isr = trng_hw->rng_isr) & (TRNG_ISR_EHR_VALID | TRNG_ISR_ERRORS)) &&
           !time_reached(until)) {
    }
    if (isr & TRNG_ISR_EHR_VALID && !(isr & TRNG_ISR_ERRORS)) {
      bool fresh = true;
      for (int i = 0; i < 6; i++) {
        out[i] = trng_hw->ehr_data[i];  // reading the last word restarts collection
        fresh = fresh && out[i] != trng_last[i];
      }
      trng_hw->rng_icr = TRNG_ISR_EHR_VALID;
      if (fresh) {
        memcpy(trng_last, out, sizeof(trng_last));
        return true;
      }
    }
    trng_sample *= 2;
    trng_restart(true);
  }
  return false;
}

void trng_init(void) {
  reset_unreset_block_num_wait_blocking(RESET_TRNG);  // whatever the boot ROM left
  trng_restart(false);
}

bool trng_read(uint8_t *out, size_t len) {
  uint32_t block[6];
  bool ok = true;
  while (len && (ok = trng_block(block))) {
    size_t n = len < sizeof(block) ? len : sizeof(block);
    memcpy(out, block, n);
    out += n;
    len -= n;
  }
  crypto_wipe(block, sizeof(block));
  return ok;
}

size_t trng_personalization(uint8_t *out, size_t cap) {
  pico_unique_board_id_t id;
  pico_get_unique_board_id(&id);
  size_t n = sizeof(id.id) < cap ? sizeof(id.id) : cap;
  memcpy(out, id.id, n);
  return n;
}
