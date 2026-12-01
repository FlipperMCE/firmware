#pragma once

#include "lvgl.h"

void gui_menu_create(lv_obj_t *screen);
void gui_menu_collect(void);
void gui_menu_reset(void);
/* Show the rows that apply to SDGecko Mode or memory card mode */
void gui_menu_set_sdgecko(bool sdgecko);
#if FLIPPERMCE_USB_MSC
void gui_menu_set_usb_status(const char *status);
#endif
