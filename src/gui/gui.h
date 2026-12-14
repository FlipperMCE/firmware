#pragma once

#include "device_mode.h"

void gui_init(void);
void gui_task(void);
void gui_request_refresh(void);
/* A card (re)loads: the loading screen until it is done */
void gui_do_gc_card_switch(void);

/* Device mode switches (device_mode.c and the modes) */
void gui_mode_switching(device_mode_t target);
void gui_mode_started(device_mode_t mode);
/* An error on the switching screen; the switch goes on or falls back */
void gui_mode_error(const char *text);
/* The current mode could not stop for the target */
void gui_mode_refused(device_mode_t target);
