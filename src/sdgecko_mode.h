#pragma once

#include <stdbool.h>

/*
 * Switching between memory card mode and SDGecko Mode, like the PS1/PS2 mode
 * switch of sd2psxtd: in place, without a reboot, and remembered in the
 * settings so the device starts in the last used mode.
 *
 * Entering stops the memory card on Core 1 at a command boundary, flushes
 * and closes the card image, unmounts the filesystem and hands Core 1, PIO0
 * and the raw microSD to SDGecko Mode. Leaving reverses that. Both ways the
 * card reads as removed for a second, so the GameCube re-detects the device.
 * Switches are requested through device_mode_request().
 */

/* After gc_init(): start in the saved mode. */
void sdgecko_mode_boot(void);

/* For device_mode: start the switch into or out of SDGecko Mode. False if
 * leaving cannot start now (still switching). */
bool sdgecko_mode_enter(void);
bool sdgecko_mode_leave(void);

/* SDGecko Mode is running and the GameCube can use it */
bool sdgecko_mode_running(void);

/* Main loop, every iteration */
void sdgecko_mode_task(void);
