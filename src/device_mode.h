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
} device_mode_t;

device_mode_t device_mode_get(void);

/* Menu and serial commands: switch to a mode. Other modes start from memory
 * card mode only. False if the switch cannot start now. */
bool device_mode_request(device_mode_t mode);

/* For the mode implementations: a switch started, or ended */
void device_mode_set(device_mode_t mode);
