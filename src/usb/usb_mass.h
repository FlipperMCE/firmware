#pragma once

#include <stdbool.h>

/* For device_mode: start exporting the microSD over USB, or retry mounting it
 * after the drive was ejected and the remount failed. */
bool usb_mass_enter(void);
bool usb_mass_retry_mount(void);

/* Main loop, every iteration */
void usb_mass_task(void);
