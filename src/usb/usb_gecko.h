#pragma once

#include <stdbool.h>
#include <stdint.h>

/*
 * USB side of USB Gecko Mode: moves the GameCube's byte stream between the
 * card layer (usbgecko.h) and the second serial port of the USB Gecko
 * profile. While no terminal has the port open, the GameCube's output is
 * kept in the PSRAM (8 MB, oldest bytes dropped first) and sent once one
 * opens it. Core 0, main loop; nothing outside that profile.
 */
void usb_gecko_task(void);

/* Mode start: forget output kept from an earlier session */
void usb_gecko_reset(void);

/* A terminal has the USB Gecko port open (DTR set) */
bool usb_gecko_connected(void);

/* GameCube output kept for the terminal, in bytes */
uint32_t usb_gecko_backlog(void);
