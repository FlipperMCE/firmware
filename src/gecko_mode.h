#pragma once

#include <stdbool.h>

/*
 * SDGecko Mode and USB Gecko Mode (CDC or FTDI-style USB device), like the
 * PS1/PS2 mode switch of sd2psXtd: in place, without a reboot, and remembered
 * in the settings so the device starts in the last used mode. Each takes Core
 * 1 and PIO0 from the memory card, SDGecko Mode also the raw microSD. The
 * device reads as removed for a second before and after a mode, so the GameCube
 * re-detects it. The GameCube can end a mode with its exit command.
 */
void sdgecko_mode_init(void);
void usbgecko_mode_init(void);
#if USBGECKO_FTDI
void usbgecko_ftdi_mode_init(void);
#endif
bool gecko_mode_task(void);
void gecko_mode_deinit(void);
