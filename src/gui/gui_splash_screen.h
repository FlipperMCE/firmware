#pragma once

#include "lvgl.h"

/* The splash screen (gui_splash_screen.c): the boot splash with the build
 * info, later the game image of the current card and the USB storage image
 * (splash.c loads them) */
extern lv_obj_t *gui_splash_scr;

/* evt: its event handler (buttons leave a game image, gui.c) */
void gui_splash_screen_create(lv_event_cb_t evt);
/* Without the build info, once the boot splash is over */
void gui_splash_screen_remove_version(void);
