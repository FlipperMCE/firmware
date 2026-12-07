#pragma once

#include "lvgl.h"

#include "device_mode.h"

void gui_menu_create(lv_obj_t *screen);
void gui_menu_collect(void);
void gui_menu_reset(void);
/* Show the mode and the rows that apply to it */
void gui_menu_set_mode(device_mode_t mode);
void gui_menu_set_usb_status(const char *status);
