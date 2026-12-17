#include "gui_main_screen.h"

#include <stdio.h>
#include <string.h>

#include "hardware/timer.h"

#include "card_config.h"
#include "card_emu/gc_mc_data_interface.h"
#include "config.h"
#include "game_db.h"
#include "gc_cardman.h"
#include "gui_assets.h"
#include "gui_widgets.h"
#include "settings.h"
#include "splash.h"

lv_obj_t *gui_main_scr;

static lv_obj_t *capacity, *encoding, *idx_lbl, *channel_lbl, *title_lbl;
static lv_obj_t *left_hint, *right_hint, *write_indicator;
static lv_style_t label_style;
static lv_anim_t label_animation;

/* Game ID cards live in DL-DOL-<id>-<region>: show <id>-<region>. */
static const char *card_display_name(const char *folder) {
    static const char prefix[] = "DL-DOL-";
    if (strncmp(folder, prefix, sizeof(prefix) - 1) == 0 && folder[sizeof(prefix) - 1])
        return folder + sizeof(prefix) - 1;
    return folder;
}

static void update_capacity(void) {
    unsigned blocks = gc_cardman_size_to_blocks(gc_cardman_get_card_size());
    if (!blocks) {
        lv_label_set_text_static(capacity, ICON_CARD_ERR "--");
        lv_obj_add_flag(encoding, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_label_set_text_fmt(capacity, ICON_CARD_OK "%u", blocks);
        lv_label_set_text_static(encoding, gc_cardman_get_card_enc() ? ICON_ENC_J : ICON_ENC_W);
        lv_obj_clear_flag(encoding, LV_OBJ_FLAG_HIDDEN);
    }
}

/* The write indicator stays at least 200 ms */
static void update_activity(void) {
    static uint64_t last_update = 0U;
    static bool write_occured = false;
    uint64_t time = time_us_64();

    write_occured |= (gc_mc_data_interface_write_occured());

    if ((time - last_update) > 200 * 1000) {
        bool visible = !lv_obj_has_flag(write_indicator, LV_OBJ_FLAG_HIDDEN);
        if (write_occured || visible)
            last_update = time;
        ui_set_visible(write_indicator, write_occured);
        write_occured = false;
    }
}

void gui_main_screen_create(lv_event_cb_t evt) {
    gui_main_scr = ui_scr_create();
    lv_obj_add_event_cb(gui_main_scr, evt, LV_EVENT_ALL, NULL);
    ui_header(gui_main_scr, &capacity, &encoding);
    update_capacity();

    lv_obj_t *card = ui_panel(gui_main_scr, 1, MAIN_HEADER_HEIGHT, 85, 28);
    lv_obj_t *channel = ui_panel(gui_main_scr, 88, MAIN_HEADER_HEIGHT, 39, 28);
    ui_panel_label(card, 3, "Card");
    ui_panel_label(channel, 3, "Chan");
    lv_anim_init(&label_animation);
    lv_anim_set_delay(&label_animation, 1000);
    lv_style_init(&label_style);
    lv_style_set_anim(&label_style, &label_animation);
    idx_lbl = ui_panel_label(card, 14, "");
    lv_label_set_long_mode(idx_lbl, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_add_style(idx_lbl, &label_style, 0);
    channel_lbl = ui_panel_label(channel, 14, "");
    title_lbl = ui_label_create_at(gui_main_scr, 2, 44, "");
    lv_label_set_long_mode(title_lbl, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_width(title_lbl, DISPLAY_WIDTH - 4);
    lv_obj_add_style(title_lbl, &label_style, 0);
    left_hint = ui_label_create_at(gui_main_scr, 2, 54, "< Ch");
    ui_label_create_at(gui_main_scr, 48, 54, "Menu");
    right_hint = ui_label_create(gui_main_scr, "Ch >");
    lv_obj_align(right_hint, LV_ALIGN_TOP_RIGHT, -2, 54);

    write_indicator = lv_obj_create(gui_main_scr);
    lv_obj_remove_style_all(write_indicator);
    lv_obj_set_pos(write_indicator, 79, 18);
    lv_obj_set_size(write_indicator, 4, 4);
    lv_obj_set_style_bg_color(write_indicator, COLOR_FG, 0);
    lv_obj_set_style_bg_opa(write_indicator, LV_OPA_COVER, 0);
    lv_obj_add_flag(write_indicator, LV_OBJ_FLAG_HIDDEN);
}

void gui_main_screen_update_hints(void) {
    bool tap_card = settings_get_tap_switches_card();
    lv_label_set_text(left_hint, tap_card ? "<Card" : "< Ch");
    lv_label_set_text(right_hint, tap_card ? "Card>" : "Ch >");
}

void gui_main_screen_update(bool force) {
    static int displayed_card_idx = -1;
    static int displayed_card_channel = -1;
    static gc_cardman_state_t cardman_state = GC_CM_STATE_NORMAL;

    if (force || displayed_card_idx != gc_cardman_get_idx() || displayed_card_channel != gc_cardman_get_channel()
        || cardman_state != gc_cardman_get_state()) {
        static char card_idx_s[8];
        static char card_channel_s[8];
        char card_name[127] = {0};

        displayed_card_idx = gc_cardman_get_idx();
        displayed_card_channel = gc_cardman_get_channel();
        const char *folder_name = gc_cardman_get_folder_name();
        cardman_state = gc_cardman_get_state();

        switch (cardman_state) {
            case GC_CM_STATE_NAMED:
            case GC_CM_STATE_GAMEID: lv_label_set_text(idx_lbl, card_display_name(folder_name)); break;
            case GC_CM_STATE_NORMAL:
            default:
                snprintf(card_idx_s, sizeof(card_idx_s), "%d", displayed_card_idx);
                lv_label_set_text(idx_lbl, card_idx_s);
                break;
        }

        snprintf(card_channel_s, sizeof(card_channel_s), "%d", displayed_card_channel);
        lv_label_set_text(channel_lbl, card_channel_s);

        card_config_read_channel_name(folder_name, folder_name, card_channel_s, card_name, sizeof(card_name));
        if (!card_name[0] && cardman_state == GC_CM_STATE_GAMEID)
            game_db_get_current_name(card_name, sizeof(card_name));
        if (!card_name[0] && cardman_state == GC_CM_STATE_NAMED)
            game_db_get_game_name(folder_name, card_name);
        lv_label_set_text(title_lbl, card_name);
        update_capacity();

        splash_update_current(folder_name, folder_name, gc_cardman_get_channel());
    }
    update_activity();
}
