cmake_minimum_required(VERSION 3.13)

# KagigataDisk as a four-channel capacitive touch sensor. Same hardware as
# example/001 and 002 (bare RP2354A, boards/pico2_rp2354a.h); USB is a single
# vendor HID interface that the GUI (example/003/gui) uses to read the raw
# measurements and tune every channel. Nothing uses the SPI side.
set(PICO_BOARD pico2_rp2354a CACHE STRING "Board type")
set(PICO_PLATFORM rp2350 CACHE STRING "Target platform")
list(APPEND PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/boards)
set(PICO_BOARD_HEADER_DIRS ${PICO_BOARD_HEADER_DIRS} CACHE STRING "" FORCE)

include(pico_sdk_import.cmake)

project(kagigatadisk_touch C CXX ASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

pico_sdk_init()

# USB IDs: VID 0xCAFE is TinyUSB's example vendor ID, as in example/001 and
# 002. The PID is 0x4005, next to 002's 0x4004, so that tools/ can tell which
# example is running. They are example IDs, not assigned to KagigataDisk: set
# your own for anything you distribute.
set(KGTOUCH_USB_VID "0xCAFE" CACHE STRING "USB vendor ID (default: TinyUSB example)")
set(KGTOUCH_USB_PID "0x4005" CACHE STRING "USB product ID (default: next to example/002's)")
set(KGTOUCH_MANUFACTURER "TinyUSB" CACHE STRING "USB manufacturer string")
set(KGTOUCH_PRODUCT "KagigataDisk Touch" CACHE STRING "USB product string")
set(KGTOUCH_GPIOS "0,1,2,7" CACHE STRING "GPIOs of touch channels 0..3 (exactly four)")
set(KGTOUCH_FW_VERSION "0.1.0" CACHE STRING "firmware version string")

foreach(v KGTOUCH_USB_VID KGTOUCH_USB_PID)
  if(NOT ${v} MATCHES "^0x[0-9a-fA-F][0-9a-fA-F]?[0-9a-fA-F]?[0-9a-fA-F]?$")
    message(FATAL_ERROR "${v} must be a 16-bit hex number like 0x1234, not '${${v}}'")
  endif()
endforeach()
foreach(v KGTOUCH_MANUFACTURER KGTOUCH_PRODUCT KGTOUCH_FW_VERSION)
  string(LENGTH "${${v}}" len)
  if(len EQUAL 0 OR len GREATER 32 OR NOT ${v} MATCHES "^[] -!#-[^-~]+$")
    message(FATAL_ERROR "${v} must be 1-32 printable ASCII characters without \" or \\")
  endif()
endforeach()
string(REPLACE "," ";" gpios "${KGTOUCH_GPIOS}")
list(LENGTH gpios n_gpios)
if(NOT n_gpios EQUAL 4)
  message(FATAL_ERROR "KGTOUCH_GPIOS needs exactly four GPIO numbers")
endif()
foreach(p IN LISTS gpios)
  if(NOT p MATCHES "^[0-9]+$" OR p GREATER 29 OR p EQUAL 12 OR p EQUAL 14 OR p EQUAL 19)
    message(FATAL_ERROR "KGTOUCH_GPIOS: '${p}' is not a free GPIO (12/14/19 are the LEDs)")
  endif()
endforeach()
list(REMOVE_DUPLICATES gpios)
list(LENGTH gpios n_gpios)
if(NOT n_gpios EQUAL 4)
  message(FATAL_ERROR "KGTOUCH_GPIOS: the four GPIOs must differ")
endif()

configure_file(src/kgtouch_config.h.in ${CMAKE_CURRENT_BINARY_DIR}/generated/kgtouch_config.h @ONLY)

set(KGTOUCH_SOURCES
    src/main.c
    src/usb_desc.c
    src/host_link.c
    src/touch.c
    src/settings.c
    src/led.c
)
add_executable(kagigatadisk_touch ${KGTOUCH_SOURCES})
set_source_files_properties(${KGTOUCH_SOURCES} PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra")

target_include_directories(kagigatadisk_touch PRIVATE src ${CMAKE_CURRENT_BINARY_DIR}/generated)

target_link_libraries(kagigatadisk_touch
    pico_stdlib
    pico_unique_id
    hardware_resets
    hardware_flash
    tinyusb_device
)

# USB is the vendor HID interface only; there is no stdio at all.
pico_enable_stdio_uart(kagigatadisk_touch 0)
pico_enable_stdio_usb(kagigatadisk_touch 0)

pico_add_extra_outputs(kagigatadisk_touch)
