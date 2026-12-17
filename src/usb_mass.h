#pragma once

#include <stdbool.h>

/* USB storage: the microSD as a USB drive, from memory card mode, until the
 * computer ejects it. Raw access: the filesystem is unmounted meanwhile. */
void usb_mass_init(void);
bool usb_mass_task(void);
void usb_mass_deinit(void);
