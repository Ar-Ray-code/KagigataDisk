// RP2350 "kagigatadisk_pqc_bench": KagigataDisk as a FIDO2 (CTAP 2.0) USB
// security key with post-quantum credentials - ML-DSA-44 / ML-DSA-65 and
// composite ML-DSA + ECDSA P-256 next to ES256 (credalg.h). USB is the only
// interface: one FIDO HID interface (usb_desc.c) carrying CTAPHID
// (ctaphid.c) and the CTAP2 authenticator (ctap2.c). User presence is a
// touch on the card-edge contacts (touch.c). Credentials are derived from a
// master secret kept with the PIN and the resident credentials in the last
// 64 KiB of flash (store.c, fstore.c).
//
// The firmware is replaced over USB alone: the KG_BOOTSEL vendor command
// (tools/kgfido.py bootsel) reboots into the RP2350 UF2 bootloader, so no one
// ever has to reach the BOOTSEL pad.
#include "board_config.h"
#include "crypto.h"
#include "ctap2.h"
#include "ctaphid.h"
#include "led.h"
#include "pico/stdlib.h"
#include "stack.h"
#include "store.h"
#include "touch.h"
#include "tusb.h"

// ---------------------------------------------------------------------------
// The main stack (stack.h)
// ---------------------------------------------------------------------------
#define STACK_FILL 0x5AC3A55Au
static uint32_t main_stack[STACK_SIZE / 4] __attribute__((aligned(8)));

size_t stack_size(void) { return sizeof(main_stack); }

size_t stack_used(void) {
  size_t i = 0;
  while (i < STACK_SIZE / 4 && main_stack[i] == STACK_FILL) i++;
  return sizeof(main_stack) - i * 4;
}

// Continues in fn on the stack [limit, top): SP = top, MSPLIM = limit.
// Never returns; interrupts use the new stack from then on too.
__attribute__((naked, noreturn)) static void switch_stack(void (*fn)(void), uint32_t *top,
                                                          uint32_t *limit) {
  (void)fn;
  (void)top;
  (void)limit;
  __asm volatile(
      "mov sp, r1\n"
      "msr msplim, r2\n"
      "bx r0\n");
}

// ---------------------------------------------------------------------------
static void __attribute__((noreturn)) run(void) {
  led_init();
  crypto_init();
  touch_init();
  // The store sits right above the end of the firmware's flash. A firmware
  // grown into it must not touch it - but still runs USB, so it can always
  // be replaced (CTAP commands then fail).
  extern char __flash_binary_end;
  if ((uintptr_t)&__flash_binary_end - XIP_BASE <= STORE_FLASH_OFFSET) store_init();
  ctap2_init();
  ctaphid_init();
  tusb_init();

  for (;;) {
    tud_task();
    ctaphid_task();
    led_update();
  }
}

int main(void) {
  for (size_t i = 0; i < STACK_SIZE / 4; i++) main_stack[i] = STACK_FILL;
  switch_stack(run, main_stack + STACK_SIZE / 4, main_stack);
}
