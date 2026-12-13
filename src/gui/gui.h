#pragma once

#include "device_mode.h"

void gui_init(void);
void gui_task(void);
void gui_request_refresh(void);
void gui_do_gc_card_switch(void);
void gui_activate_sd_mode(void);
/* SDGecko / USB Gecko Mode switch (gecko_mode.c) */
void gui_mode_switching(device_mode_t target);
void gui_mode_error(const char *text);
void gui_mode_refused(void);
void gui_mode_activate(void);
/* USB storage (usb_mass.c) */
void gui_usb_storage_activate(void);
void gui_usb_storage_denied(void);
void gui_usb_storage_error(void);
void gui_usb_storage_leave(void);
