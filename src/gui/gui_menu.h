#pragma once

#include "lvgl.h"

void gui_menu_create(lv_obj_t *screen);
void gui_menu_collect(void);
void gui_menu_reset(void);
#if FLIPPERMCE_USB_MSC
void gui_menu_set_usb_status(const char *status);
#endif
