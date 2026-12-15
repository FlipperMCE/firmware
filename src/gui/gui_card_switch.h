#pragma once

#include "lvgl.h"

/* The loading screen (gui_card_switch.c): a card loads, or a mode stops and
 * the microSD is mounted again. Shows a progress bar or an error. */
extern lv_obj_t *gui_card_switch_scr;

void gui_card_switch_create(void);
/* The bar at 0 %, with this text (NULL: the card manager's) */
void gui_card_switch_show(const char *text);
/* The bar at progress %, with the card manager's text, when it changed */
void gui_card_switch_progress(int progress);
/* An error instead of the bar */
void gui_card_switch_error(const char *text);
