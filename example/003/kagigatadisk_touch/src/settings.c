#include "settings.h"

#include <string.h>

#include "board_config.h"
#include "hardware/flash.h"
#include "hardware/regs/addressmap.h"
#include "hardware/sync.h"
#include "touch.h"

#define SET_MAGIC 0x3154474Bu  // "KGT1"
#define SET_VERSION 1u

typedef struct {
  uint32_t magic;
  uint32_t version;
  kt_config_t cfg;
  uint32_t crc;
} record_t;

_Static_assert(sizeof(record_t) <= FLASH_PAGE_SIZE, "one page");

static uint32_t crc32(const uint8_t *p, size_t n) {
  uint32_t c = 0xFFFFFFFFu;
  while (n--) {
    c ^= *p++;
    for (int i = 0; i < 8; i++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
  }
  return ~c;
}

static const record_t *stored(void) {
  return (const record_t *)(XIP_BASE + SETTINGS_FLASH_OFFSET);
}

static bool valid(const record_t *r) {
  return r->magic == SET_MAGIC && r->version == SET_VERSION &&
         r->crc == crc32((const uint8_t *)r, offsetof(record_t, crc));
}

bool settings_load(kt_config_t *cfg) {
  const record_t *r = stored();
  if (valid(r)) {
    *cfg = r->cfg;
    touch_sanitize(cfg);
    return true;
  }
  touch_default_config(cfg);
  return false;
}

bool settings_save(const kt_config_t *cfg) {
  uint8_t page[FLASH_PAGE_SIZE];
  memset(page, 0xFF, sizeof page);
  record_t *r = (record_t *)page;
  r->magic = SET_MAGIC;
  r->version = SET_VERSION;
  r->cfg = *cfg;
  r->crc = crc32((const uint8_t *)r, offsetof(record_t, crc));

  uint32_t irq = save_and_disable_interrupts();
  flash_range_erase(SETTINGS_FLASH_OFFSET, SETTINGS_FLASH_SIZE);
  flash_range_program(SETTINGS_FLASH_OFFSET, page, FLASH_PAGE_SIZE);
  restore_interrupts(irq);

  const record_t *back = stored();
  return valid(back) && memcmp(&back->cfg, cfg, sizeof *cfg) == 0;
}
