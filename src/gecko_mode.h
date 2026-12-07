#pragma once

#include <stdbool.h>

#include "device_mode.h"

/*
 * Switching between memory card mode and a gecko mode (SDGecko Mode or USB
 * Gecko Mode), like the PS1/PS2 mode switch of sd2psxtd: in place, without a
 * reboot, and remembered in the settings so the device starts in the last
 * used mode.
 *
 * Entering stops the memory card on Core 1 at a command boundary, flushes
 * and closes the card image, unmounts the filesystem and hands Core 1 and
 * PIO0 (and for SDGecko Mode the raw microSD) to the gecko mode. Leaving
 * reverses that. Both ways the device reads as removed for a second, so the
 * GameCube re-detects it. Switches are requested through device_mode_request().
 */

/* After gc_init(): start in the saved mode. */
void gecko_mode_boot(void);

/* For device_mode: start the switch into a gecko mode (DEVICE_MODE_SDGECKO,
 * DEVICE_MODE_USBGECKO), also straight from the other gecko mode, or back
 * out of it. False if the switch cannot start now (still switching). */
bool gecko_mode_enter(device_mode_t target);
bool gecko_mode_leave(void);

/* The gecko mode is running and the GameCube can use it */
bool gecko_mode_running(void);

/* Main loop, every iteration */
void gecko_mode_task(void);
