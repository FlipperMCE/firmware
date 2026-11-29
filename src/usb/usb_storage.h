#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Enable raw MSC access after the caller has acquired exclusive SD ownership. */
bool usb_storage_begin(uint32_t sectors);

/* True only after a synchronized START STOP UNIT eject command was acknowledged. */
bool usb_storage_ejected(void);

/* Disable all raw callbacks, regardless of how the USB session ended. */
void usb_storage_end(void);
