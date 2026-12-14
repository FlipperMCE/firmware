#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "usb_gecko_port.h"

/*
 * USB side of USB Gecko Mode: moves the GameCube's byte stream between the
 * card layer (usbgecko.h) and a port on the computer: the second serial port
 * (usb_gecko_cdc_port) or the FTDI device (usb_ftdi_port). While no program
 * has the port open, the GameCube's output is kept in the PSRAM (8 MB, oldest
 * bytes dropped first) and sent once one opens it. Core 0, main loop.
 */

/* Mode start, with an empty backlog */
void usb_gecko_start(const usb_gecko_port_t *port);
void usb_gecko_stop(void);
void usb_gecko_task(void);

/* A program on the computer has the port open */
bool usb_gecko_connected(void);

/* GameCube output kept for the computer, in bytes */
uint32_t usb_gecko_backlog(void);
