// CTAPHID (CTAP 2.0 section 8.1): messages over 64-byte HID reports, split
// into an init packet and continuation packets, on channels the platform
// allocates with INIT. Supported: INIT, PING, WINK, CBOR (-> ctap2.c), CANCEL,
// KEEPALIVE and ERROR; no U2F MSG (the NMSG capability says so) and no LOCK.
//
// Vendor commands (0x40-0x7F), used by tools/kgfido.py:
//   KG_BOOTSEL (0x70)  payload ignored: erase every credential, the PIN and the
//                      master secret, then reboot into the UF2 bootloader so
//                      the firmware can be replaced over USB alone. Needs a
//                      finger held on the contacts for 3 s (all LEDs lit
//                      meanwhile).
//                      Credentials never survive a firmware change.
//                      Response [status]; the reboot follows ~100 ms later.
//   KG_TOUCH (0x71)    touch sensor readings, for checking/tuning the sensor:
//                      [touched, n, n x (gpio, raw u16le, base u16le, threshold u16le)]
//   KG_INFO (0x72)     a line of text: firmware version and settings
//   KG_SELFTEST (0x73) [type, message (<= 1024 bytes)]: key generation, signing
//                      and verification on the key with a fixed, public test
//                      key of that credential type (credalg.h), never one of
//                      the key's secrets, so it needs no touch. Response
//                      (little-endian): [status, type, verified, 0,
//                      pubkey_us u32, sign_us u32, verify_us u32,
//                      stack_used u32, stack_size u32, arena_used u32,
//                      arena_size u32, pk_len u16, sig_len u16, pk, sig];
//                      tools/kgfido.py selftest checks the signature on the PC.
//   KG_BENCH (0x74)    [type, iters u16le (1-400), msg_len u16le (<= 1024),
//                      first u32le]:
//                      repeats KG_SELFTEST's operations with a new public
//                      test key and message each time and returns every
//                      timing (bench.h); tools/kgfido.py bench. No touch.
#ifndef CTAPHID_H
#define CTAPHID_H

#include <stdbool.h>
#include <stdint.h>

#define CTAPHID_VENDOR_BOOTSEL 0x70
#define CTAPHID_VENDOR_TOUCH 0x71
#define CTAPHID_VENDOR_INFO 0x72
#define CTAPHID_VENDOR_SELFTEST 0x73
#define CTAPHID_VENDOR_BENCH 0x74

void ctaphid_init(void);

// Call from the main loop after tud_task().
void ctaphid_task(void);

// Waits up to 30 s for a touch while a command runs, sending KEEPALIVE
// (UPNEEDED) every 100 ms and answering other channels CHANNEL_BUSY.
// Returns a CTAP2 status: CTAP2_OK, CTAP2_ERR_KEEPALIVE_CANCEL (CANCEL or
// INIT on the command's channel) or CTAP2_ERR_USER_ACTION_TIMEOUT.
uint8_t ctaphid_wait_up(void);

// For a command that computes for a while (ML-DSA): keeps USB going, sends
// KEEPALIVE(PROCESSING) every 100 ms and answers other channels
// CHANNEL_BUSY. False once the platform cancelled the command (CANCEL or
// INIT on its channel). Call it often (pqc_progress_fn).
bool ctaphid_processing(void);

#endif  // CTAPHID_H
