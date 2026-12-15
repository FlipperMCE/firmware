#include "gui_card_switch.h"

#include "config.h"
#include "gc_cardman.h"
#include "gui_assets.h"
#include "gui_widgets.h"

#define PROGRESS_WIDTH (DISPLAY_WIDTH - 10)

lv_obj_t *gui_card_switch_scr;

static lv_obj_t *heading, *track, *bar, *pct, *text_lbl;
static lv_style_t style_inv;
static int displayed_progress = -1;

void gui_card_switch_create(void) {
    lv_style_init(&style_inv);
    lv_style_set_bg_opa(&style_inv, LV_OPA_COVER);
    lv_style_set_bg_color(&style_inv, COLOR_FG);
    lv_style_set_border_color(&style_inv, COLOR_BG);
    lv_style_set_line_color(&style_inv, COLOR_BG);
    lv_style_set_arc_color(&style_inv, COLOR_BG);
    lv_style_set_text_color(&style_inv, COLOR_BG);
    lv_style_set_outline_color(&style_inv, COLOR_BG);

    gui_card_switch_scr = ui_scr_create();

    heading = ui_label_create_at(gui_card_switch_scr, 0, 0, "Loading card");
    lv_obj_add_style(heading, &style_inv, 0);
    lv_obj_set_size(heading, DISPLAY_WIDTH, 12);
    lv_obj_set_style_pad_top(heading, 2, 0);
    lv_obj_set_style_text_align(heading, LV_TEXT_ALIGN_CENTER, 0);

    pct = ui_label_create_at(gui_card_switch_scr, 4, 15, "0%");
    lv_obj_set_style_text_font(pct, &gui_number_font, 0);

    track = ui_panel(gui_card_switch_scr, 3, 36, DISPLAY_WIDTH - 6, 11);
    bar = lv_obj_create(gui_card_switch_scr);
    lv_obj_remove_style_all(bar);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(bar, 5, 38);
    lv_obj_set_size(bar, 0, 7);
    lv_obj_set_style_bg_color(bar, COLOR_FG, 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);

    text_lbl = ui_label_create_at(gui_card_switch_scr, 4, 51, "");
    lv_obj_set_width(text_lbl, DISPLAY_WIDTH - 8);
    lv_label_set_long_mode(text_lbl, LV_LABEL_LONG_CLIP);
}

static void set_progress(int progress) {
    displayed_progress = progress;
    lv_obj_set_width(bar, (lv_coord_t)(PROGRESS_WIDTH * progress / 100));
    lv_label_set_text_fmt(pct, "%d%%", progress);
}

void gui_card_switch_show(const char *text) {
    lv_label_set_text_static(heading, "Loading card");
    ui_set_visible(pct, true);
    ui_set_visible(track, true);
    ui_set_visible(bar, true);
    lv_obj_set_y(text_lbl, 51);
    lv_label_set_long_mode(text_lbl, LV_LABEL_LONG_CLIP);
    set_progress(0);
    if (text)
        lv_label_set_text_static(text_lbl, text);
    else
        lv_label_set_text(text_lbl, gc_cardman_get_progress_text());
}

void gui_card_switch_progress(int progress) {
    progress = LV_CLAMP(0, progress, 100);
    if (progress == displayed_progress)
        return;
    set_progress(progress);
    lv_label_set_text(text_lbl, gc_cardman_get_progress_text());
}

void gui_card_switch_error(const char *text) {
    lv_label_set_text_static(heading, "SD Error");
    ui_set_visible(pct, false);
    ui_set_visible(track, false);
    ui_set_visible(bar, false);
    lv_obj_set_y(text_lbl, 24);
    lv_label_set_long_mode(text_lbl, LV_LABEL_LONG_WRAP);
    lv_label_set_text(text_lbl, text);
}
