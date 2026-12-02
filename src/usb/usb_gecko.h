#pragma once

#include <stdbool.h>

/*
 * USB side of USB Gecko Mode: moves the GameCube's byte stream between the
 * card layer (usbgecko.h) and the second serial port of the USB Gecko
 * profile. Core 0, main loop; nothing outside that profile.
 */
void usb_gecko_task(void);

/* A terminal has the USB Gecko port open (DTR set) */
bool usb_gecko_connected(void);
