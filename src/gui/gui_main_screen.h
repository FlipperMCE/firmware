#pragma once

#include <stdbool.h>

#include "lvgl.h"

/* The memory card's main screen (gui_main_screen.c): capacity and encoding,
 * card and channel, the game's name, the button hints and the write
 * indicator */
extern lv_obj_t *gui_main_scr;

/* evt: the screen's event handler (buttons, gui.c) */
void gui_main_screen_create(lv_event_cb_t evt);
/* The arrow hints: the short tap switches the card or the channel */
void gui_main_screen_update_hints(void);
/* force: the card again, also when the card manager shows no change */
void gui_main_screen_update(bool force);
