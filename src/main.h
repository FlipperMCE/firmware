#pragma once

#include <stdbool.h>

#include "settings.h"

/*
 * main.c runs the selected mode (settings_get_mode(true)) as sd2psXtd does:
 * init, its task every main loop pass until it returns false, deinit. A task
 * returns false once another mode is selected; a mode that ends itself (an
 * exit command, an ejected drive) selects the next one first.
 */

/* How long the device reads as removed when a mode drove the card slot: the
 * GameCube only re-initialises a device after it has seen it disappear */
#define MODE_REMOVAL_MS 1000u

/* The mode running, or starting or stopping */
device_mode_t main_mode_running(void);
/* A mode is starting or stopping, or another one is selected */
bool main_mode_switching(void);
/* Menu and serial commands. False if the mode cannot be selected now (it
 * runs already, a switch is under way, or the running mode refuses). */
bool main_mode_request(device_mode_t mode);

/* For the modes, while they start or stop: */
/* sleeps, keeping USB, the GUI and the serial port going */
void main_sleep_ms(unsigned ms);
/* mounts the microSD again after raw access (retried, the GUI shows a
 * failure) and reloads the settings from it */
void main_remount_sd(void);
