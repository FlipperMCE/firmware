#include "gui_widgets.h"

#include "config.h"
#include "gui_assets.h"

lv_obj_t *ui_scr_create(void) {
    lv_obj_t *obj = lv_obj_create(NULL);
    lv_obj_add_flag(obj, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_group_add_obj(lv_group_get_default(), obj);
    return obj;
}

lv_obj_t *ui_label_create(lv_obj_t *parent, const char *text) {
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    return label;
}

lv_obj_t *ui_label_create_at(lv_obj_t *parent, int x, int y, const char *text) {
    lv_obj_t *label = ui_label_create(parent, text);
    lv_obj_set_align(label, LV_ALIGN_TOP_LEFT);
    lv_obj_set_pos(label, (lv_coord_t)x, (lv_coord_t)y);
    return label;
}

lv_obj_t *ui_panel(lv_obj_t *parent, lv_coord_t x, lv_coord_t y, lv_coord_t width, lv_coord_t height) {
    lv_obj_t *panel = lv_obj_create(parent);
    lv_obj_remove_style_all(panel);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(panel, x, y);
    lv_obj_set_size(panel, width, height);
    lv_obj_set_style_border_width(panel, 1, 0);
    lv_obj_set_style_border_color(panel, COLOR_FG, 0);
    return panel;
}

lv_obj_t *ui_panel_label(lv_obj_t *panel, lv_coord_t y, const char *text) {
    lv_obj_t *label = ui_label_create(panel, text);
    lv_obj_set_width(label, LV_PCT(100));
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, y);
    return label;
}

/* Status text left, GameCube mark right, and a status glyph next to the mark. */
void ui_header(lv_obj_t *scr, lv_obj_t **status, lv_obj_t **badge) {
    *status = ui_label_create_at(scr, 3, (MAIN_HEADER_HEIGHT - GUI_STATUS_ICON_HEIGHT) / 2, "");
    lv_obj_set_style_text_font(*status, &gui_status_font, 0);

    lv_obj_t *icon = lv_img_create(scr);
    lv_img_set_src(icon, &gui_gc_icon);
    lv_obj_align(icon, LV_ALIGN_TOP_RIGHT, -2, (MAIN_HEADER_HEIGHT - GUI_GC_ICON_HEIGHT) / 2);

    if (badge) {
        /* The glyph's advance leaves the gap to the mark */
        *badge = ui_label_create(scr, ICON_ENC_W);
        lv_obj_set_style_text_font(*badge, &gui_status_font, 0);
        lv_obj_align_to(*badge, icon, LV_ALIGN_OUT_LEFT_MID, 0, 0);
    }
}

lv_obj_t *ui_indicator(lv_obj_t *parent, lv_coord_t x, lv_coord_t y) {
    lv_obj_t *indicator = lv_obj_create(parent);
    lv_obj_remove_style_all(indicator);
    lv_obj_set_pos(indicator, x, y);
    lv_obj_set_size(indicator, 4, 4);
    lv_obj_set_style_bg_color(indicator, COLOR_FG, 0);
    lv_obj_set_style_bg_opa(indicator, LV_OPA_COVER, 0);
    lv_obj_add_flag(indicator, LV_OBJ_FLAG_HIDDEN);
    return indicator;
}

void ui_set_visible(lv_obj_t *obj, bool visible) {
    if (visible == lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) {
        if (visible)
            lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
        else
            lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

/* 512-byte sectors as MB, or GB from 1000 MB on */
void ui_label_set_size(lv_obj_t *label, const char *prefix, uint32_t sectors) {
    const uint32_t mib = sectors / 2048u;
    if (mib >= 1000u)
        lv_label_set_text_fmt(label, "%s%lu.%luGB", prefix, (unsigned long)(mib / 1024u),
                              (unsigned long)(mib % 1024u * 10u / 1024u));
    else
        lv_label_set_text_fmt(label, "%s%lu.%luMB", prefix, (unsigned long)mib,
                              (unsigned long)(sectors % 2048u * 10u / 2048u));
}

/* Bytes as B, KB or MB */
void ui_label_set_bytes(lv_obj_t *label, uint32_t bytes) {
    if (bytes >= 1024u * 1024u)
        lv_label_set_text_fmt(label, "%lu.%luMB", (unsigned long)(bytes >> 20),
                              (unsigned long)((bytes & 0xFFFFFu) * 10u >> 20));
    else if (bytes >= 1024u)
        lv_label_set_text_fmt(label, "%luKB", (unsigned long)(bytes >> 10));
    else
        lv_label_set_text_fmt(label, "%luB", (unsigned long)bytes);
}
