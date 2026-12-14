#pragma once

#include "device_mode.h"

/*
 * SDGecko Mode and USB Gecko Mode (CDC or FTDI-style USB device), like the
 * PS1/PS2 mode switch of sd2psXtd: in place, without a reboot, and remembered
 * in the settings so the device starts in the last used mode. Each takes Core
 * 1 and PIO0 from the memory card, SDGecko Mode also the raw microSD. The
 * device reads as removed for a second before a mode starts, so the GameCube
 * re-detects it. The GameCube can end a mode with its exit command.
 */
extern const run_mode_t sdgecko_mode;
extern const run_mode_t usbgecko_mode;
#if USBGECKO_FTDI
extern const run_mode_t usbgecko_ftdi_mode;
#endif
