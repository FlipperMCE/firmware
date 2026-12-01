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
 */

/* After gc_init(): start in the saved mode. */
void sdgecko_mode_boot(void);

/* Ask for a mode switch (menu, serial, GameCube exit command). Returns false
 * if the request cannot be taken now (busy, USB storage, already there). */
bool sdgecko_mode_request(bool sdgecko);

/* SDGecko Mode is running or being switched to or from: memory card code
 * (gc_task, USB storage) must not run. */
bool sdgecko_mode_active(void);

/* Plain memory card mode: no SDGecko switch running or pending */
bool sdgecko_mode_is_mc(void);

/* SDGecko Mode is running and the GameCube can use it */
bool sdgecko_mode_running(void);

/* Main loop, every iteration. Also runs the GUI while active. */
void sdgecko_mode_task(void);
