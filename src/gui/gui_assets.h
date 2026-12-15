#pragma once

#include "lvgl.h"

/* Fonts and icons of the GUI (gui_assets.c) */

enum { GUI_STATUS_ICON_HEIGHT = 12, GUI_GC_ICON_HEIGHT = 12 };

/* Private-use glyphs from the GUI-v2 card status header, plus the card
 * encoding (Western / Japanese) and the SD Gecko card. */
#define ICON_CARD_OK  "\xee\x80\x80"
#define ICON_CARD_ERR "\xee\x80\x81"
#define ICON_ENC_W    "\xee\x80\x82"
#define ICON_ENC_J    "\xee\x80\x83"
#define ICON_SD       "\xee\x80\x84"

/* Large numerals; any other text in the normal font */
extern const lv_font_t gui_number_font;
/* The ICON_* glyphs, GUI_STATUS_ICON_HEIGHT high */
extern const lv_font_t gui_status_font;
/* 3x5 pixels, capitals and digits (the splash's version string) */
extern const lv_font_t gui_tiny_font;
/* The GameCube mark, GUI_GC_ICON_HEIGHT high */
extern const lv_img_dsc_t gui_gc_icon;
