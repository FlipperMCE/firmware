#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "usb_gecko_port.h"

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

void usb_ftdi_restart_transfer(uint8_t ep);

/* Start-up, microSD mounted: read the file. True if the mode is usable. */
bool usb_ftdi_load(void);
bool usb_ftdi_available(void);

/* The byte stream for usb_gecko.h. Connection is inferred from DTR or
 * recent reads when DTR is unused or a reset/purge overrides low DTR. */
extern const usb_gecko_port_t usb_ftdi_port;
