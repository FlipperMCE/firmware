#pragma once

#include <stdbool.h>

#include "lvgl.h"

/* The screens of SDGecko Mode, USB Gecko Mode and MMCE exclusive mode
 * (gui_counters.c): header, two counters with activity dots, a text line.
 * Only the gecko modes have a menu: in exclusive mode the console owns the
 * SD card. */
typedef struct {
    lv_obj_t *scr, *status, *left, *right, *left_dot, *right_dot, *text, *menu;
} counter_screen_t;

extern counter_screen_t gui_sdgecko_screen, gui_usbgecko_screen, gui_exclusive_screen;

/* gecko_menu: the gecko screens' event handler (menu button) */
void gui_counters_create(lv_event_cb_t gecko_menu);

/* force: everything now; otherwise a few times a second while counting */
void gui_sdgecko_screen_update(bool force);
void gui_usbgecko_screen_update(bool force);
void gui_exclusive_screen_update(bool force);
