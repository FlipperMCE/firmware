#pragma once

#include <stdbool.h>

/* All session calls and CDC stdio access must run on core 0. */
void usb_session_init(void);
void usb_session_task(void);

/* What the device offers besides the serial port and picotool's reset
 * interface. Changing it re-enumerates the device. */
typedef enum {
    USB_PROFILE_SERIAL,
    USB_PROFILE_STORAGE,   /* USB mass storage */
    USB_PROFILE_GECKO,     /* a second serial port for USB Gecko Mode */
    USB_PROFILE_GECKO_FTDI, /* USB Gecko Mode as an FTDI device only (usb_ftdi.h) */
} usb_profile_t;

void usb_session_set_profile(usb_profile_t profile);
usb_profile_t usb_session_profile(void);
void usb_session_disconnect(void);

/* A terminal has the command port open (DTR) */
bool usb_session_terminal_connected(void);
/* Sends buffered output until room bytes are free (or no terminal reads) */
void usb_session_drain(unsigned room);
