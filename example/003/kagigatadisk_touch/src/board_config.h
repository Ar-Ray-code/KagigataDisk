// Board / pin configuration for the KagigataDisk PCB (RP2354A), touch sensor.
//
// Same hardware use as example/002: only USB is connected, and the four GPIO
// contacts of the TF-card-shaped edge are the capacitive touch channels
// (touch.c). Here they are four independent sensors:
//
//   channel | connector pin | 001's SPI signal | RP2350 GPIO (default)
//   --------+---------------+------------------+----------------------
//   0       | 2             | CS               | GPIO0
//   1       | 3             | MOSI             | GPIO1
//   2       | 5             | SCK              | GPIO2
//   3       | 7             | MISO             | GPIO7
//   (4 / 6: 3.3 V / GND)
#ifndef BOARD_CONFIG_H
#define BOARD_CONFIG_H

#include "kgtouch_config.h"
#include "pico.h"
#include "proto.h"

// LED1 any channel touched, LED2 host command traffic, LED3 heartbeat.
#define PIN_LED_TOUCH 19  // LED1
#define PIN_LED_HOST 14   // LED2
#define PIN_LED_BEAT 12   // LED3

// The tuning is kept in the last 4 KiB sector of flash (settings.c). The
// firmware must end below it (main.c checks). example/002's store ignores a
// sector it does not know, so going back to 002 is safe.
#define SETTINGS_FLASH_SIZE 4096u
#define SETTINGS_FLASH_OFFSET (PICO_FLASH_SIZE_BYTES - SETTINGS_FLASH_SIZE)

#endif  // BOARD_CONFIG_H
