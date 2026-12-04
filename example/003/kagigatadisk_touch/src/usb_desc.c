// The USB device: one vendor-defined HID interface (usage page 0xFF00) with a
// 64-byte input and output report, no report IDs. A HID device needs no
// driver on any OS, and Linux exposes it as a hidraw node the GUI opens.
// Identifiers and strings come from the KGTOUCH_* build variables.
//
// The default VID is TinyUSB's example vendor ID (0xCAFE), as in example/001
// and 002; the PID 0x4005 is next to 002's 0x4004. They are not USB
// identifiers assigned to KagigataDisk products: a product built from this
// code needs its own (KGTOUCH_USB_VID / KGTOUCH_USB_PID).
#include <string.h>

#include "kgtouch_config.h"
#include "pico/unique_id.h"
#include "tusb.h"

enum { STR_LANG, STR_MANUFACTURER, STR_PRODUCT, STR_SERIAL };

static const tusb_desc_device_t desc_device = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = 0x00,  // per interface
    .bDeviceSubClass = 0x00,
    .bDeviceProtocol = 0x00,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = KGTOUCH_USB_VID,
    .idProduct = KGTOUCH_USB_PID,
    .bcdDevice = 0x0100,
    .iManufacturer = STR_MANUFACTURER,
    .iProduct = STR_PRODUCT,
    .iSerialNumber = STR_SERIAL,
    .bNumConfigurations = 1,
};

const uint8_t *tud_descriptor_device_cb(void) { return (const uint8_t *)&desc_device; }

static const uint8_t desc_report[] = {TUD_HID_REPORT_DESC_GENERIC_INOUT(CFG_TUD_HID_EP_BUFSIZE)};

const uint8_t *tud_hid_descriptor_report_cb(uint8_t instance) {
  (void)instance;
  return desc_report;
}

#define EP_HID_OUT 0x01
#define EP_HID_IN 0x81
#define HID_POLL_MS 1
#define CONFIG_TOTAL_LEN (TUD_CONFIG_DESC_LEN + TUD_HID_INOUT_DESC_LEN)

static const uint8_t desc_config[] = {
    TUD_CONFIG_DESCRIPTOR(1, 1, 0, CONFIG_TOTAL_LEN, 0x00, 100),
    TUD_HID_INOUT_DESCRIPTOR(0, 0, HID_ITF_PROTOCOL_NONE, sizeof(desc_report), EP_HID_OUT,
                             EP_HID_IN, CFG_TUD_HID_EP_BUFSIZE, HID_POLL_MS),
};

const uint8_t *tud_descriptor_configuration_cb(uint8_t index) {
  (void)index;
  return desc_config;
}

const uint16_t *tud_descriptor_string_cb(uint8_t index, uint16_t langid) {
  (void)langid;
  static uint16_t desc[1 + 32];
  static char serial[2 * PICO_UNIQUE_BOARD_ID_SIZE_BYTES + 1];
  const char *s;
  switch (index) {
    case STR_LANG:
      desc[1] = 0x0409;  // English (US)
      desc[0] = (uint16_t)((TUSB_DESC_STRING << 8) | 4);
      return desc;
    case STR_MANUFACTURER:
      s = KGTOUCH_MANUFACTURER;
      break;
    case STR_PRODUCT:
      s = KGTOUCH_PRODUCT;
      break;
    case STR_SERIAL:
      pico_get_unique_board_id_string(serial, sizeof(serial));
      s = serial;
      break;
    default:
      return NULL;
  }
  size_t n = strlen(s);
  if (n > 32) n = 32;
  for (size_t i = 0; i < n; i++) desc[1 + i] = (uint8_t)s[i];
  desc[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2 * n + 2));
  return desc;
}

// No feature/input reports are served over the control pipe.
uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type,
                               uint8_t *buffer, uint16_t reqlen) {
  (void)instance;
  (void)report_id;
  (void)report_type;
  (void)buffer;
  (void)reqlen;
  return 0;
}
