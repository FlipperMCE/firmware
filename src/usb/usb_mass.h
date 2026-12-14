#pragma once

#include "device_mode.h"

/* USB storage: the microSD as a USB drive, from memory card mode, until the
 * computer ejects it. Raw access: the filesystem is unmounted meanwhile. */
extern const run_mode_t usb_storage_mode;
