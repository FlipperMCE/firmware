#pragma once

#include <stdbool.h>

/*
 * What Core 1, PIO0 and the microSD are used for. Memory card mode is the
 * default; SDGecko Mode, USB Gecko Mode and USB storage take them over and
 * hand them back.
 * A mode is current from the moment its switch was accepted until it has
 * handed back, so only one switch runs at a time.
 */
typedef enum {
    DEVICE_MODE_MC,
    DEVICE_MODE_SDGECKO,
    DEVICE_MODE_USBGECKO,
    DEVICE_MODE_USB_STORAGE,
    DEVICE_MODE_USBGECKO_FTDI, /* USB Gecko Mode as an FTDI device (usb_ftdi.h) */
} device_mode_t;

static inline bool device_mode_is_usbgecko(device_mode_t mode) {
    return mode == DEVICE_MODE_USBGECKO || mode == DEVICE_MODE_USBGECKO_FTDI;
}

static inline bool device_mode_is_gecko(device_mode_t mode) {
    return mode == DEVICE_MODE_SDGECKO || device_mode_is_usbgecko(mode);
}

device_mode_t device_mode_get(void);

/* Menu and serial commands: switch to a mode. Other modes start from memory
 * card mode only. False if the switch cannot start now. */
bool device_mode_request(device_mode_t mode);

/* For the mode implementations: a switch started, or ended */
void device_mode_set(device_mode_t mode);
