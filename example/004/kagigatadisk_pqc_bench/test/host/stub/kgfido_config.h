// Host build (test/host): the defaults of CMakeLists.txt (self attestation,
// composite algorithms on).
#ifndef KGFIDO_CONFIG_H
#define KGFIDO_CONFIG_H
#define KGFIDO_USB_VID 0xCAFE
#define KGFIDO_USB_PID 0x4004
#define KGFIDO_MANUFACTURER "TinyUSB"
#define KGFIDO_PRODUCT "TinyUSB Device"
#define KGFIDO_FW_VERSION "host"
#define KGFIDO_AAGUID_BYTES 0
#define KGFIDO_ATTEST_BATCH 0
#define KGFIDO_ATTEST_KEY_BYTES 0
#define KGFIDO_ATTEST_CERT_BYTES 0
#define KGFIDO_ATTEST_CERT_LEN 0
#define KGFIDO_TOUCH_PIN_MASK 0x87u
#define KGFIDO_TOUCH_MIN_DELTA 20u
#define KGFIDO_TOUCH_PCT 20u
#define KGFIDO_COMPOSITE 1
#define KGFIDO_COSE_MLDSA44_ES256 (-54)
#define KGFIDO_COSE_MLDSA65_ES256 (-55)
#endif
