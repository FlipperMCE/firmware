#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

/* Building blocks of the GUI's screens (gui_widgets.c) */

#define COLOR_FG lv_color_white()
#define COLOR_BG lv_color_black()

/* Height of the header (ui_header()) */
enum { MAIN_HEADER_HEIGHT = 14 };

/* A screen in the default input group */
lv_obj_t *ui_scr_create(void);
lv_obj_t *ui_label_create(lv_obj_t *parent, const char *text);
lv_obj_t *ui_label_create_at(lv_obj_t *parent, int x, int y, const char *text);
/* A framed box, and a centred label in it */
lv_obj_t *ui_panel(lv_obj_t *parent, lv_coord_t x, lv_coord_t y, lv_coord_t width, lv_coord_t height);
lv_obj_t *ui_panel_label(lv_obj_t *panel, lv_coord_t y, const char *text);
/* Status text left, GameCube mark right, and a status glyph (badge, if not
 * NULL) next to the mark */
void ui_header(lv_obj_t *scr, lv_obj_t **status, lv_obj_t **badge);
/* A 4x4 activity dot, hidden */
lv_obj_t *ui_indicator(lv_obj_t *parent, lv_coord_t x, lv_coord_t y);
void ui_set_visible(lv_obj_t *obj, bool visible);
/* 512-byte sectors as MB, or GB from 1000 MB on */
void ui_label_set_size(lv_obj_t *label, const char *prefix, uint32_t sectors);
/* Bytes as B, KB or MB */
void ui_label_set_bytes(lv_obj_t *label, uint32_t bytes);
