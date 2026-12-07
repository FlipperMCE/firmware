#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * USB Gecko Mode with an FTDI-style USB device instead of a second CDC port
 * (CMake option FLIPPERMCE_USBGECKO_FTDI). The firmware carries no USB IDs
 * for it: vendor and product ID, release and strings come from the user's
 * .flippermce/USBGeckoFTDI.ini on the microSD, read once at start-up. Without
 * a usable file the mode is not offered.
 *
 * The device has a single vendor interface (bulk IN 0x81, OUT 0x02) and
 * answers the FTDI vendor requests a serial driver sends. EEPROM writes are
 * ignored and reads return an erased EEPROM. There is no command port and no
 * reset interface while it runs.
 */

#define USB_FTDI_CONFIG_PATH ".flippermce/USBGeckoFTDI.ini"

/* Start-up, microSD mounted: read the file. True if the mode is usable. */
bool usb_ftdi_load(void);
bool usb_ftdi_available(void);

/* The byte stream, like tud_cdc_n_*() (usb_gecko.c). Connected: a program
 * on the computer has the port open (DTR), or reads it if DTR is unused. */
bool usb_ftdi_connected(void);
uint32_t usb_ftdi_write_available(void);
uint32_t usb_ftdi_write(const uint8_t *data, uint32_t len);
void usb_ftdi_flush(void);
uint32_t usb_ftdi_read_available(void);
uint32_t usb_ftdi_read(uint8_t *data, uint32_t max);
